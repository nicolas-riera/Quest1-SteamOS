// Quest1-SteamOS installer: installs SteamOS on an Oculus Quest 1 from Windows, from start to finish.
//
// The PC only drives: adb/fastboot (bundled) start the installer's micro Linux in the headset's RAM, which downloads
// everything itself through tunnels this app opens over USB and installs or updates the system on the headset's own
// storage; the app flashes the boot image at the end. See installer/README.md for the whole design.
package main

import (
	_ "embed"
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"sync"

	webview2 "github.com/jchv/go-webview2"
)

//go:embed ui.html
var uiHTML string

// Version is set at build time (-ldflags "-X main.Version=0.0.1").
var Version = "dev"

const (
	prebuiltBase = "https://github.com/nicolas-riera/Quest1-SteamOS/releases/latest/download/" // the last release's files
	agentURL     = "http://192.168.77.1:8077"
	metaBuild    = "49845030443200410" // the Meta build our bundled tracking stack comes from
	minBattery   = 50
)

type App struct {
	w      webview2.WebView
	work   string // %TEMP%\quest1-steamos: adb/fastboot, the window's data
	big    string // the installer and boot images: %TEMP%\quest1-steamos\work
	dev    *Device
	mu     sync.Mutex
	busy   bool
	serial string
	agent  *Agent               // the installer running on the headset (Connect)
	unlend chan struct{}        // closed: the tunnels lent to the last installer stop (Agent.Tunnel)
	latest string               // the published version's commit
	sink   func(map[string]any) // tests: gets the events in place of the page
}

// emit sends an event to the page: q1.on({type: ...}).
func (a *App) emit(v map[string]any) {
	if a.sink != nil {
		a.sink(v)
		return
	}
	b, _ := json.Marshal(v)
	a.w.Dispatch(func() { a.w.Eval("q1.on(" + string(b) + ")") })
}

func (a *App) log(format string, args ...any) {
	a.emit(map[string]any{"type": "log", "line": fmt.Sprintf(format, args...)})
}

// start runs fn once at a time, in the background; a failure is shown on the page.
func (a *App) start(name string, fn func() error) {
	a.mu.Lock()
	if a.busy {
		a.mu.Unlock()
		return
	}
	a.busy = true
	a.mu.Unlock()
	go func() {
		err := fn()
		a.mu.Lock()
		a.busy = false
		a.mu.Unlock()
		if err != nil {
			a.emit(map[string]any{"type": "error", "phase": name, "message": err.Error()})
		}
	}()
}

func main() {
	work := filepath.Join(os.TempDir(), "quest1-steamos")
	os.MkdirAll(work, 0o755)
	w := webview2.NewWithOptions(webview2.WebViewOptions{
		AutoFocus: true,
		DataPath:  filepath.Join(work, "webview"),
		WindowOptions: webview2.WindowOptions{
			Title: "Quest1-SteamOS installer " + Version, Width: 920, Height: 680, Center: true,
		},
	})
	if w == nil {
		msgBox("Quest1-SteamOS installer", "Microsoft Edge WebView2 is missing. Install it from "+
			"https://developer.microsoft.com/microsoft-edge/webview2/ and start the installer again.")
		return
	}
	defer w.Destroy()
	a := &App{w: w, work: work, big: filepath.Join(work, "work")}
	dev, err := NewDevice(filepath.Join(work, "platform-tools"))
	if err != nil {
		msgBox("Quest1-SteamOS installer", "Could not unpack adb/fastboot: "+err.Error())
		return
	}
	a.dev = dev
	w.Bind("q1Version", func() string { return Version })
	w.Bind("q1Check", func() { a.start("check", a.Check) })
	w.Bind("q1Install", func() { a.start("install", a.Install) })
	w.Bind("q1Connect", func() { a.start("connect", a.Connect) })
	w.Bind("q1Update", func() { a.start("install", a.Update) })
	w.Bind("q1Back", func() { a.start("install", a.Back) })
	w.Bind("q1Repair", func() { a.start("install", a.Repair) })
	w.Bind("q1Resume", func() { a.start("install", a.Resume) })
	w.Bind("q1Open", func(url string) { exec.Command("rundll32", "url.dll,FileProtocolHandler", url).Start() })
	w.SetHtml(uiHTML)
	w.Run()
}
