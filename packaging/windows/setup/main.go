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
	appName   = "RemoteDesk"
	loginURL  = "https://your-server.example.com:8443"
	authKey   = "REDACTED_AUTHKEY"
	uninstKey = `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RemoteDesk`
)

var (
	user32      = syscall.NewLazyDLL("user32.dll")
	messageBoxW = user32.NewProc("MessageBoxW")
	logFile     *os.File
)

func msg(title, text string, flags uint) {
	t, _ := syscall.UTF16PtrFromString(text)
	c, _ := syscall.UTF16PtrFromString(title)
	messageBoxW.Call(0, uintptr(unsafe.Pointer(t)), uintptr(unsafe.Pointer(c)), uintptr(flags))
}

func logf(format string, a ...any) {
	line := fmt.Sprintf(format, a...)
	if logFile != nil {
		fmt.Fprintf(logFile, "%s %s\r\n", time.Now().Format("2006-01-02 15:04:05"), line)
		logFile.Sync()
	}
}

func fatal(text string) {
	logf("失败: %s", text)
	msg(appName, text+"\r\n\r\n安装日志："+logPath(), 0x10) // MB_ICONERROR
	os.Exit(1)
}

func programData() string {
	if v := os.Getenv("ProgramData"); v != "" {
		return v
	}
	return `C:\ProgramData`
}

func logPath() string { return filepath.Join(programData(), appName, "install.log") }

func openLog() {
	dir := filepath.Join(programData(), appName)
	if err := os.MkdirAll(dir, 0o755); err == nil {
		logFile, _ = os.OpenFile(logPath(), os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o644)
	}
}

func programFiles() string {
	if v := os.Getenv("ProgramW6432"); v != "" {
		return v
	}
	return os.Getenv("ProgramFiles")
}

func appDir() string { return filepath.Join(programFiles(), appName) }

func run(name string, args ...string) string {
	logf("执行: %s %s", name, strings.Join(args, " "))
	cmd := exec.Command(name, args...)
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	out, err := cmd.CombinedOutput()
	text := strings.TrimSpace(string(out))
	if err != nil {
		logf("返回: %s (%v)", text, err)
		return text + " " + err.Error()
	}
	logf("返回: %s", text)
	return text
}

// 被占用的文件（正在运行的 tailscaled.exe 之类）没法覆盖写，但可以改名挪开。
// 挪到 xxx.rdold 再写新文件，装完再删，删不掉就留给卸载/重启。
func stash(target string) (string, error) {
	for i := 0; i < 100; i++ {
		alt := fmt.Sprintf("%s.rdold%d", target, i)
		if _, err := os.Stat(alt); err == nil {
			continue
		}
		if err := os.Rename(target, alt); err == nil {
			return alt, nil
		} else {
			return "", err
		}
	}
	return "", fmt.Errorf("找不到可用的临时名字")
}

func extract(dest string) ([]string, error) {
	var stashed []string
	zr, err := zip.NewReader(bytes.NewReader(payload), int64(len(payload)))
	if err != nil {
		return stashed, err
	}
	for _, f := range zr.File {
		target := filepath.Join(dest, f.Name)
		if !strings.HasPrefix(target, filepath.Clean(dest)+string(os.PathSeparator)) {
			continue
		}
		if f.FileInfo().IsDir() {
			if err := os.MkdirAll(target, 0o755); err != nil {
				return stashed, err
			}
			continue
		}
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return stashed, err
		}
		rc, err := f.Open()
		if err != nil {
			return stashed, err
		}
		out, err := os.Create(target)
		if err != nil {
			// 文件被占用：挪开再写
			if alt, e2 := stash(target); e2 == nil {
				stashed = append(stashed, alt)
				out, err = os.Create(target)
			}
		}
		if err != nil {
			rc.Close()
			return stashed, fmt.Errorf("%s（%v）", f.Name, err)
		}
		_, err = io.Copy(out, rc)
		out.Close()
		rc.Close()
		if err != nil {
			return stashed, err
		}
	}
	return stashed, nil
}

func shortcut(lnk, target, icon string) {
	ps := fmt.Sprintf(
		`$s=(New-Object -COM WScript.Shell).CreateShortcut('%s');$s.TargetPath='%s';$s.IconLocation='%s';$s.WorkingDirectory='%s';$s.Save()`,
		lnk, target, icon, filepath.Dir(target))
	run("powershell", "-NoProfile", "-NonInteractive", "-Command", ps)
}

// 覆盖安装时，正在运行的壳和 tailscaled 会锁住文件导致解压失败。
// 先把指向本目录的进程/服务停掉，装完再拉起来。
func releaseLocks(dest string) {
	run("taskkill", "/IM", "RemoteDesk.exe", "/F")
	q := strings.ReplaceAll(dest, `'`, `''`)
	run("powershell", "-NoProfile", "-NonInteractive", "-Command",
		fmt.Sprintf(`Get-Process tailscaled,sunshine,RemoteDesk -ErrorAction SilentlyContinue | Where-Object { $_.Path -like '%s*' } | Stop-Process -Force`, q))
	// 停服务要等它真停，否则 exe 还锁着
	if strings.Contains(run("sc", "qc", "Tailscale"), dest) {
		run("sc", "stop", "Tailscale")
		for i := 0; i < 10; i++ {
			if strings.Contains(run("sc", "query", "Tailscale"), "STOPPED") {
				break
			}
			time.Sleep(1 * time.Second)
		}
	}
	time.Sleep(1 * time.Second)
}

func install() {
	openLog()
	logf("===== 开始安装 %s =====", appName)

	dest := appDir()
	logf("安装目录: %s", dest)
	releaseLocks(dest)

	var stashed []string
	var err error
	for i := 0; i < 3; i++ {
		if stashed, err = extract(dest); err == nil {
			break
		}
		time.Sleep(2 * time.Second)
	}
	if err != nil {
		fatal("解压失败：" + err.Error())
	}
	for _, s := range stashed {
		os.Remove(s) // 删不掉就下次再说，不影响使用
	}

	exe := filepath.Join(dest, "RemoteDesk.exe")
	if _, err := os.Stat(exe); err != nil {
		fatal("安装包不完整，找不到 RemoteDesk.exe：" + err.Error())
	}
	logf("解压完成")

	// 网络层：注册为系统服务，开机自启
	tailscaled := filepath.Join(dest, "bin", "tailscaled.exe")
	tailscale := filepath.Join(dest, "bin", "tailscale.exe")
	// 跑着的还是挪开前的旧进程，先停掉，下面重新注册启动
	if strings.Contains(run("sc", "qc", "Tailscale"), dest) {
		run("sc", "stop", "Tailscale")
	}
	run(tailscaled, "install-system-daemon")
	// 固定 UDP 端口，随机端口打洞基本必然失败只能靠中继
	run("sc", "config", "Tailscale", "binPath=", `"`+tailscaled+`" --port=41641`)
	// 一次把需要接受入站的组件全部放行，别一个个踩
	for _, exe := range []string{
		tailscaled,
		filepath.Join(dest, "bin", "sunshine", "sunshine.exe"),
		filepath.Join(dest, "RemoteDesk.exe"),
	} {
		name := "RemoteDesk-" + strings.TrimSuffix(filepath.Base(exe), ".exe")
		run("netsh", "advfirewall", "firewall", "add", "rule", "name="+name,
			"dir=in", "action=allow", "program="+exe, "enable=yes", "profile=any")
	}
	// 被控端端口段（TCP 47984-48010 / UDP 47998-48000），程序路径变了也不会被挡
	run("netsh", "advfirewall", "firewall", "add", "rule", "name=RemoteDesk-Ports-TCP",
		"dir=in", "action=allow", "protocol=TCP", "localport=47984-48010",
		"enable=yes", "profile=any")
	run("netsh", "advfirewall", "firewall", "add", "rule", "name=RemoteDesk-Ports-UDP",
		"dir=in", "action=allow", "protocol=UDP", "localport=47998-48010",
		"enable=yes", "profile=any")
	run("sc", "start", "Tailscale")
	time.Sleep(3 * time.Second)
	host, _ := os.Hostname()
	run(tailscale, "up", "--login-server="+loginURL, "--authkey="+authKey,
		"--hostname="+host, "--accept-dns=false", "--accept-routes=false", "--timeout=30s")

	// 被控端配置目录放开给普通用户
	confDir := filepath.Join(programData(), "Sunshine")
	os.MkdirAll(confDir, 0o755)
	run("icacls", confDir, "/grant", "*S-1-5-32-545:(OI)(CI)M", "/T", "/C")
	run(filepath.Join(dest, "bin", "sunshine", "sunshine.exe"), "--creds", "remotedesk", "remotedesk")
	// 被控端要能从外部连进来，否则只有本机能用
	run("netsh", "advfirewall", "firewall", "add", "rule", "name=RemoteDesk-Sunshine",
		"dir=in", "action=allow",
		"program="+filepath.Join(dest, "bin", "sunshine", "sunshine.exe"),
		"enable=yes", "profile=any")

	icon := filepath.Join(dest, "remotedesk.ico")
	pub := os.Getenv("PUBLIC")
	if pub == "" {
		pub = `C:\Users\Public`
	}
	shortcut(filepath.Join(pub, "Desktop", appName+".lnk"), exe, icon)
	shortcut(filepath.Join(programData(), `Microsoft\Windows\Start Menu\Programs`, appName+".lnk"), exe, icon)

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

	logf("安装完成，准备启动")
	msg(appName, "安装完成。\r\n\r\n桌面和开始菜单里都有 RemoteDesk 图标。\r\n若打不开，日志在：\r\n"+logPath(), 0x40)

	// 通过 explorer 拉起，避免子进程继承管理员权限
	run("explorer.exe", exe)
}

func uninstall() {
	openLog()
	logf("===== 开始卸载 =====")
	dest := appDir()
	run(filepath.Join(dest, "bin", "tailscaled.exe"), "uninstall-system-daemon")
	run("netsh", "advfirewall", "firewall", "delete", "rule", "name=RemoteDesk-Tailscaled")
	run("netsh", "advfirewall", "firewall", "delete", "rule", "name=RemoteDesk-Sunshine")
	run("netsh", "advfirewall", "firewall", "delete", "rule", "name=RemoteDesk-RemoteDesk")
	run("netsh", "advfirewall", "firewall", "delete", "rule", "name=RemoteDesk-Ports-TCP")
	run("netsh", "advfirewall", "firewall", "delete", "rule", "name=RemoteDesk-Ports-UDP")
	pub := os.Getenv("PUBLIC")
	if pub == "" {
		pub = `C:\Users\Public`
	}
	os.Remove(filepath.Join(pub, "Desktop", appName+".lnk"))
	os.Remove(filepath.Join(programData(), `Microsoft\Windows\Start Menu\Programs`, appName+".lnk"))
	run("reg", "delete", uninstKey, "/f")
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
