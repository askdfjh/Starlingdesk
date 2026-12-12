package main

import (
	"archive/zip"
	"bytes"
	_ "embed"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

//go:embed payload.zip
var payload []byte

const (
	appName    = "RemoteDesk"
	loginURL   = "https://your-server.example.com:8443"
	authKey    = "REDACTED_AUTHKEY"
	uninstKey  = `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RemoteDesk`
)

var (
	user32      = syscall.NewLazyDLL("user32.dll")
	messageBoxW = user32.NewProc("MessageBoxW")
)

func msg(title, text string, flags uint) {
	t, _ := syscall.UTF16PtrFromString(text)
	c, _ := syscall.UTF16PtrFromString(title)
	messageBoxW.Call(0, uintptr(unsafe.Pointer(t)), uintptr(unsafe.Pointer(c)), uintptr(flags))
}

func fatal(text string) {
	msg(appName, text, 0x10) // MB_ICONERROR
	os.Exit(1)
}

func programFiles() string {
	if v := os.Getenv("ProgramW6432"); v != "" {
		return v
	}
	return os.Getenv("ProgramFiles")
}

func appDir() string { return filepath.Join(programFiles(), appName) }

func run(name string, args ...string) string {
	cmd := exec.Command(name, args...)
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	out, err := cmd.CombinedOutput()
	if err != nil {
		return strings.TrimSpace(string(out)) + " " + err.Error()
	}
	return strings.TrimSpace(string(out))
}

func extract(dest string) error {
	zr, err := zip.NewReader(bytes.NewReader(payload), int64(len(payload)))
	if err != nil {
		return err
	}
	for _, f := range zr.File {
		target := filepath.Join(dest, f.Name)
		if !strings.HasPrefix(target, filepath.Clean(dest)+string(os.PathSeparator)) {
			continue
		}
		if f.FileInfo().IsDir() {
			if err := os.MkdirAll(target, 0o755); err != nil {
				return err
			}
			continue
		}
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return err
		}
		rc, err := f.Open()
		if err != nil {
			return err
		}
		out, err := os.Create(target)
		if err != nil {
			rc.Close()
			return err
		}
		_, err = io.Copy(out, rc)
		out.Close()
		rc.Close()
		if err != nil {
			return err
		}
	}
	return nil
}

func shortcut(lnk, target, icon string) {
	ps := fmt.Sprintf(
		`$s=(New-Object -COM WScript.Shell).CreateShortcut('%s');$s.TargetPath='%s';$s.IconLocation='%s';$s.WorkingDirectory='%s';$s.Save()`,
		lnk, target, icon, filepath.Dir(target))
	run("powershell", "-NoProfile", "-NonInteractive", "-Command", ps)
}

func install() {
	dest := appDir()
	if err := extract(dest); err != nil {
		fatal("解压失败：" + err.Error())
	}

	// 网络层：注册为系统服务，开机自启
	tailscaled := filepath.Join(dest, "bin", "tailscaled.exe")
	tailscale := filepath.Join(dest, "bin", "tailscale.exe")
	run(tailscaled, "install-system-daemon")
	run("sc", "start", "Tailscale")
	time.Sleep(3 * time.Second)
	// 用内置密钥接入，用户端不需要登录
	host, _ := os.Hostname()
	run(tailscale, "up", "--login-server="+loginURL, "--authkey="+authKey,
		"--hostname="+host, "--accept-dns=false", "--accept-routes=false", "--timeout=30s")

	// 被控端配置目录放开给普通用户，否则桌面程序写不进凭据与日志
	programData := os.Getenv("ProgramData")
	if programData == "" {
		programData = `C:\ProgramData`
	}
	confDir := filepath.Join(programData, "Sunshine")
	os.MkdirAll(confDir, 0o755)
	run("icacls", confDir, "/grant", "*S-1-5-32-545:(OI)(CI)M", "/T", "/C")
	run(filepath.Join(dest, "bin", "sunshine", "sunshine.exe"), "--creds", "remotedesk", "remotedesk")

	exe := filepath.Join(dest, "RemoteDesk.exe")
	icon := filepath.Join(dest, "remotedesk.ico")
	pub := os.Getenv("PUBLIC")
	if pub == "" {
		pub = `C:\Users\Public`
	}
	shortcut(filepath.Join(pub, "Desktop", appName+".lnk"), exe, icon)
	shortcut(filepath.Join(os.Getenv("ProgramData"), `Microsoft\Windows\Start Menu\Programs`, appName+".lnk"), exe, icon)

	// 卸载入口
	self, _ := os.Executable()
	uninst := filepath.Join(dest, "uninstall.exe")
	if data, err := os.ReadFile(self); err == nil {
		os.WriteFile(uninst, data, 0o755)
	}
	run("reg", "add", uninstKey, "/v", "DisplayName", "/t", "REG_SZ", "/d", appName, "/f")
	run("reg", "add", uninstKey, "/v", "DisplayVersion", "/t", "REG_SZ", "/d", "1.0.0", "/f")
	run("reg", "add", uninstKey, "/v", "Publisher", "/t", "REG_SZ", "/d", "RemoteDesk", "/f")
	run("reg", "add", uninstKey, "/v", "DisplayIcon", "/t", "REG_SZ", "/d", icon, "/f")
	run("reg", "add", uninstKey, "/v", "UninstallString", "/t", "REG_SZ", "/d", `"`+uninst+`" --uninstall`, "/f")
	run("reg", "add", uninstKey, "/v", "NoModify", "/t", "REG_DWORD", "/d", "1", "/f")

	cmd := exec.Command(exe)
	cmd.Dir = dest
	cmd.Start()
}

func uninstall() {
	dest := appDir()
	run(filepath.Join(dest, "bin", "tailscaled.exe"), "uninstall-system-daemon")
	pub := os.Getenv("PUBLIC")
	if pub == "" {
		pub = `C:\Users\Public`
	}
	os.Remove(filepath.Join(pub, "Desktop", appName+".lnk"))
	os.Remove(filepath.Join(os.Getenv("ProgramData"), `Microsoft\Windows\Start Menu\Programs`, appName+".lnk"))
	run("reg", "delete", uninstKey, "/f")
	// 自己正在运行，交给 cmd 延迟删除
	run("cmd", "/c", "start", "", "/min", "cmd", "/c",
		fmt.Sprintf(`ping -n 3 127.0.0.1 >nul & rmdir /s /q "%s"`, dest))
}

func main() {
	for _, a := range os.Args[1:] {
		if a == "--uninstall" {
			uninstall()
			return
		}
	}
	install()
}
