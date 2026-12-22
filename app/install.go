package main

import (
	"bufio"
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

// Our logs in the installed system (issue #116, device/q1-log.py): off for this, the normal install; a closed-testing
// build of the app (issue #75) sets them on, so that testers can send them. The user can change it later on SteamVR's
// "Oculus Quest" settings page.
const installLogs = "off"

// room needed on the PC: adb and fastboot, the installer image (~35 MB), the boot image (~21 MB), the window's data. The
// headset downloads and installs on its own storage.
const needBytes = 300e6

type manifest struct {
	Commit string
	Files  map[string]struct {
		Size   int64
		Sha256 string
	}
}

// what the installer on the headset says of it (installer/agent.py GET /info)
type info struct {
	Battery  *int
	Slot     string
	System   string // "steamos", "partial" (an install that was interrupted), or nothing of ours
	Version  string
	Commit   string
	Previous string
	Rc       *int
	Error    *struct{ Message string }
	Result   *struct {
		Id, Commit, Boot string
		Slot             string
	}
}

func (a *App) step(id, status string) {
	a.emit(map[string]any{"type": "step", "step": id, "status": status})
}

// startInstaller fetches the installer image and starts it on the headset: the micro Linux, loaded in RAM by the
// bootloader, nothing written. Then the headset's way out to the internet: connections we open to it.
func (a *App) startInstaller() (*Agent, info, error) {
	var in info
	a.step("files", "start")
	var man manifest
	if err := getJSON(prebuiltBase+"manifest.json", &man); err != nil {
		return nil, in, fmt.Errorf("the project's files: %w", err)
	}
	a.latest = man.Commit
	os.MkdirAll(a.big, 0o755)
	img, m := filepath.Join(a.big, "installer.img"), man.Files["installer.img"]
	if err := download(prebuiltBase+"installer.img", img, m.Sha256, func(n int64) {
		a.progress("files", n, m.Size)
	}); err != nil {
		return nil, in, fmt.Errorf("installer.img: %w", err)
	}
	a.step("files", "done")

	a.step("boot", "start")
	if a.dev.AdbDevices()[a.serial] == "device" {
		a.dev.Adb(a.serial, "reboot", "bootloader")
	}
	if err := a.dev.WaitFastboot(a.serial, 90*time.Second); err != nil {
		return nil, in, err
	}
	if out, err := a.dev.Fastboot(a.serial, "boot", img); err != nil {
		return nil, in, fmt.Errorf("fastboot boot: %s", out)
	}
	ag := &Agent{base: agentURL}
	if err := ag.Wait(3 * time.Minute); err != nil {
		return nil, in, errors.New("the installer did not come up on the USB network (is the USB NCM driver installed?)")
	}
	a.stopTunnels()
	a.unlend = make(chan struct{})
	for i := 0; i < 4; i++ {
		go ag.Tunnel(a.unlend)
	}
	if err := ag.Get("/info", &in); err != nil {
		return nil, in, err
	}
	a.step("boot", "done")
	return ag, in, nil
}

// stopTunnels ends the ones of the installer before: they dialled a headset that had left until the program ended.
func (a *App) stopTunnels() {
	if a.unlend != nil {
		close(a.unlend)
		a.unlend = nil
	}
}

// waitCharge: the headset must not run out of battery while its storage is written: at least minBattery %, as at the
// start (it charges on the cable meanwhile).
func (a *App) waitCharge(ag *Agent) {
	a.step("charge", "start")
	for {
		var in info
		if err := ag.Get("/info", &in); err != nil || in.Battery == nil || *in.Battery >= minBattery {
			break
		}
		a.progress("charge", int64(*in.Battery), minBattery)
		a.log("battery at %d %%: charging to %d %% before writing to the headset", *in.Battery, minBattery)
		time.Sleep(30 * time.Second)
	}
	a.step("charge", "done")
}

// Install: the whole sequence once the user accepted the wipe. The headset formats its userdata and installs into it;
// its boot partitions still hold what they held until that is finished, then they are flashed from here, last.
// Interrupted before that, it goes on from where it stopped the next time.
func (a *App) Install() error {
	if a.serial == "" {
		return errors.New("run the checks first")
	}
	ag, _, err := a.startInstaller()
	if err != nil {
		return err
	}
	a.waitCharge(ag)
	if err := a.follow(ag, "/install", map[string]any{"wipe": true, "logs": installLogs, "time": time.Now().Unix()}); err != nil {
		return err
	}
	return a.flash(ag, true)
}

// Connect: a headset that runs SteamOS (or whose install was interrupted), put in its bootloader by the user. Starts the
// installer on it and shows what it found; the user then chooses (Update, Back, Install).
func (a *App) Connect() error {
	a.agent = nil
	a.serial = ""
	for end := time.Now().Add(5 * time.Minute); a.serial == "" && time.Now().Before(end); time.Sleep(time.Second) {
		switch d := a.dev.FastbootDevices(); len(d) {
		case 0:
		case 1:
			a.serial = d[0]
		default:
			return errors.New("more than one device is in fastboot mode: keep only the headset plugged in")
		}
	}
	if a.serial == "" {
		return errors.New("no headset in bootloader mode was found")
	}
	if p := a.dev.Getvar(a.serial, "product"); p != "monterey" {
		return fmt.Errorf("this is not an Oculus Quest 1 (%s)", p)
	}
	if a.dev.Getvar(a.serial, "unlocked") != "yes" {
		return errors.New("the bootloader is locked: this headset cannot run SteamOS")
	}
	ag, in, err := a.startInstaller()
	if err != nil {
		return err
	}
	a.agent = ag
	a.emit(map[string]any{"type": "found", "system": in.System, "version": in.Version, "commit": in.Commit,
		"previous": in.Previous, "latest": a.latest})
	return nil
}

// Update: the SteamOS on the headset brought to the published version. Its files, settings and games stay; the version
// it had stays too, until the next update.
func (a *App) Update() error { return a.maintain("/update") }

// Back: the version before the last update again.
func (a *App) Back() error { return a.maintain("/rollback") }

// Repair: the boot image of the version in use written again to both slots: an installation whose last step was missed, or
// a headset that no longer starts it.
func (a *App) Repair() error {
	if a.agent == nil {
		return errors.New("no headset is connected")
	}
	if err := a.follow(a.agent, "/boot", map[string]any{"time": time.Now().Unix()}); err != nil {
		return err
	}
	return a.flash(a.agent, true)
}

// Resume: an install that was interrupted goes on (what it wiped is gone already).
func (a *App) Resume() error {
	if a.agent == nil {
		return errors.New("no headset is connected")
	}
	a.waitCharge(a.agent)
	if err := a.follow(a.agent, "/install", map[string]any{"wipe": true, "logs": installLogs, "time": time.Now().Unix()}); err != nil {
		return err
	}
	return a.flash(a.agent, true)
}

func (a *App) maintain(path string) error {
	if a.agent == nil {
		return errors.New("no headset is connected")
	}
	a.waitCharge(a.agent)
	if err := a.follow(a.agent, path, map[string]any{"time": time.Now().Unix()}); err != nil {
		return err
	}
	return a.flash(a.agent, false)
}

// flash ends the work with the boot image of the version that was made, taken from the headset (the one its own system
// holds). An update only writes the slot in use: the other one keeps the image that works, and the system writes it too
// once the new version runs well (installer/update.py).
func (a *App) flash(ag *Agent, first bool) error {
	a.step("flash", "start")
	var in info
	if err := ag.Get("/info", &in); err != nil {
		return err
	}
	var cmds [][]string
	if in.Result != nil && in.Result.Boot != "" {
		boot := filepath.Join(a.big, "boot.img")
		if err := ag.Save("/boot.img", boot); err != nil {
			return fmt.Errorf("the boot image: %w", err)
		}
		if first {
			cmds = [][]string{{"flash", "boot_a", boot}, {"flash", "boot_b", boot},
				{"erase", "system_a"}, {"erase", "system_b"}, {"set_active", "a"}}
		} else if in.Result.Slot == "a" || in.Result.Slot == "b" {
			cmds = [][]string{{"flash", "boot_" + in.Result.Slot, boot}}
		}
	} else if first {
		return errors.New("the headset made no boot image")
	}
	ag.Post("/reboot", map[string]any{"target": "bootloader"}, nil)
	if err := a.dev.WaitFastboot(a.serial, 2*time.Minute); err != nil {
		return err
	}
	for i, c := range cmds {
		a.log("fastboot %s", strings.Join(c, " "))
		if out, err := a.dev.Fastboot(a.serial, c...); err != nil {
			return fmt.Errorf("fastboot %s: %s", strings.Join(c, " "), out)
		}
		a.progress("flash", int64(i+1), int64(len(cmds)))
	}
	a.dev.Fastboot(a.serial, "reboot")
	a.step("flash", "done")
	a.agent = nil
	a.stopTunnels()
	os.RemoveAll(a.big)
	a.emit(map[string]any{"type": "done", "first": first})
	return nil
}

func (a *App) progress(step string, done, total int64) {
	a.emit(map[string]any{"type": "progress", "step": step, "done": done, "total": total})
}

// follow starts a job on the headset and turns its "@step"/"@progress" lines into the page's bars.
func (a *App) follow(ag *Agent, path string, body map[string]any) error {
	var ev struct {
		Next, Total int
		Lines       []string
		State       string
	}
	if err := ag.Get("/events?from=0", &ev); err != nil {
		return err
	}
	n, misses := ev.Total, 0
	if err := ag.Post(path, body, nil); err != nil {
		return err
	}
	for {
		if err := ag.Get("/events?from="+strconv.Itoa(n), &ev); err != nil {
			// a busy headset answers late, a cable moves: the work goes on there, so ask again for a while
			if misses++; misses > 60 {
				return err
			}
			time.Sleep(2 * time.Second)
			continue
		}
		misses = 0
		for _, l := range ev.Lines {
			kind, js, _ := strings.Cut(l, " ")
			var m map[string]any
			if (kind == "@step" || kind == "@progress" || kind == "@plan") && json.Unmarshal([]byte(js), &m) == nil {
				m["type"] = kind[1:]
				a.emit(m)
			} else {
				a.emit(map[string]any{"type": "log", "line": l})
			}
		}
		n = ev.Next
		if (ev.State == "done" || ev.State == "failed") && len(ev.Lines) == 0 {
			if ev.State == "failed" {
				var in info
				if ag.Get("/info", &in) == nil && in.Error != nil {
					return errors.New(in.Error.Message)
				}
				return fmt.Errorf("%s failed on the headset (see the details)", path[1:])
			}
			return nil
		}
		if len(ev.Lines) == 0 {
			time.Sleep(time.Second)
		}
	}
}

// --- the agent (installer/agent.py) --------------------------------------------------------------------

type Agent struct{ base string }

var client = &http.Client{Timeout: 10 * time.Minute}

func (g *Agent) Get(path string, v any) error {
	r, err := client.Get(g.base + path)
	if err != nil {
		return err
	}
	defer r.Body.Close()
	if r.StatusCode >= 300 {
		b, _ := io.ReadAll(r.Body)
		return fmt.Errorf("agent %s: %s %s", path, r.Status, b)
	}
	return json.NewDecoder(r.Body).Decode(v)
}

func (g *Agent) Post(path string, body, v any) error {
	b, _ := json.Marshal(body)
	r, err := client.Post(g.base+path, "application/json", bytes.NewReader(b))
	if err != nil {
		return err
	}
	defer r.Body.Close()
	if r.StatusCode >= 300 {
		e, _ := io.ReadAll(r.Body)
		return fmt.Errorf("agent %s: %s %s", path, r.Status, e)
	}
	if v != nil {
		return json.NewDecoder(r.Body).Decode(v)
	}
	return nil
}

func (g *Agent) Wait(timeout time.Duration) error {
	var info map[string]any
	c := &http.Client{Timeout: 3 * time.Second}
	for end := time.Now().Add(timeout); time.Now().Before(end); time.Sleep(2 * time.Second) {
		if r, err := c.Get(g.base + "/info"); err == nil {
			json.NewDecoder(r.Body).Decode(&info)
			r.Body.Close()
			return nil
		}
	}
	return errors.New("no agent")
}

// Save writes what the agent sends for path into a file.
func (g *Agent) Save(path, out string) error {
	r, err := client.Get(g.base + path)
	if err != nil {
		return err
	}
	defer r.Body.Close()
	if r.StatusCode != 200 {
		return errors.New(r.Status)
	}
	f, err := os.Create(out)
	if err != nil {
		return err
	}
	n, err := io.Copy(f, r.Body)
	if e := f.Close(); err == nil {
		err = e
	}
	if err == nil && n != r.ContentLength {
		err = errors.New("incomplete")
	}
	return err
}

// Tunnel lends the headset one outgoing connection at a time (installer/agent.py GET /tunnel): the headset
// sends "host:port\n", we connect there, answer "OK\n" and copy bytes both ways. Only outgoing connections
// from the PC, so no firewall prompt. Until stop is closed.
func (g *Agent) Tunnel(stop <-chan struct{}) {
	host := strings.TrimPrefix(g.base, "http://")
	for {
		wait := time.Duration(0)
		if err := g.tunnelOnce(host); err != nil {
			wait = time.Second
		}
		select {
		case <-stop:
			return
		case <-time.After(wait):
		}
	}
}

func (g *Agent) tunnelOnce(host string) error {
	c, err := net.DialTimeout("tcp", host, 10*time.Second)
	if err != nil {
		return err
	}
	fmt.Fprintf(c, "GET /tunnel HTTP/1.1\r\nHost: headset\r\nUpgrade: q1tunnel\r\nConnection: Upgrade\r\n\r\n")
	br := bufio.NewReader(c)
	status, err := br.ReadString('\n')
	if err != nil || !strings.Contains(status, " 101 ") {
		c.Close()
		return errors.New("tunnel refused")
	}
	for {
		l, err := br.ReadString('\n')
		if err != nil {
			c.Close()
			return err
		}
		if l == "\r\n" {
			break
		}
	}
	target, err := br.ReadString('\n')
	if err != nil {
		c.Close()
		return err
	}
	t, err := net.DialTimeout("tcp", strings.TrimSpace(target), 30*time.Second)
	if err != nil {
		c.Write([]byte("NO\n"))
		c.Close()
		return nil
	}
	c.Write([]byte("OK\n"))
	go func() {
		io.Copy(t, br) // what the headset sends (buffered bytes first)
		t.(*net.TCPConn).CloseWrite()
	}()
	go func() {
		io.Copy(c, t)
		c.(*net.TCPConn).CloseWrite()
		c.Close()
		t.Close()
	}()
	return nil
}

// --- downloads and system helpers ---------------------------------------------------------------------------

type counter struct {
	r io.Reader
	n int64
	f func(int64)
	t time.Time
}

func (c *counter) Read(p []byte) (int, error) {
	n, err := c.r.Read(p)
	c.n += int64(n)
	if time.Since(c.t) > 300*time.Millisecond || err == io.EOF {
		c.t = time.Now()
		c.f(c.n)
	}
	return n, err
}

func getJSON(url string, v any) error {
	r, err := client.Get(url)
	if err != nil {
		return err
	}
	defer r.Body.Close()
	if r.StatusCode != 200 {
		return fmt.Errorf("%s: %s", url, r.Status)
	}
	return json.NewDecoder(r.Body).Decode(v)
}

// download fetches url to out unless out already has the wanted sha256.
func download(url, out, want string, prog func(int64)) error {
	if sum, err := fileSha256(out); err == nil && sum == want {
		return nil
	}
	r, err := client.Get(url)
	if err != nil {
		return err
	}
	defer r.Body.Close()
	if r.StatusCode != 200 {
		return fmt.Errorf("%s: %s", url, r.Status)
	}
	f, err := os.Create(out + ".part")
	if err != nil {
		return err
	}
	h := sha256.New()
	_, err = io.Copy(io.MultiWriter(f, h), &counter{r: r.Body, f: prog})
	f.Close()
	if err != nil {
		return err
	}
	if got := hex.EncodeToString(h.Sum(nil)); got != want {
		os.Remove(out + ".part")
		return fmt.Errorf("sha256 %s, expected %s", got, want)
	}
	return os.Rename(out+".part", out)
}

func fileSha256(p string) (string, error) {
	f, err := os.Open(p)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	if _, err := io.Copy(h, f); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

var (
	kernel32      = syscall.NewLazyDLL("kernel32.dll")
	getDiskFreeEx = kernel32.NewProc("GetDiskFreeSpaceExW")
	user32        = syscall.NewLazyDLL("user32.dll")
	messageBoxW   = user32.NewProc("MessageBoxW")
)

func freeSpace(dir string) (uint64, error) {
	var free uint64
	p, _ := syscall.UTF16PtrFromString(dir)
	if r, _, err := getDiskFreeEx.Call(uintptr(unsafe.Pointer(p)), uintptr(unsafe.Pointer(&free)), 0, 0); r == 0 {
		return 0, err
	}
	return free, nil
}

func msgBox(title, text string) {
	t, _ := syscall.UTF16PtrFromString(title)
	m, _ := syscall.UTF16PtrFromString(text)
	messageBoxW.Call(0, uintptr(unsafe.Pointer(m)), uintptr(unsafe.Pointer(t)), 0x10)
}
