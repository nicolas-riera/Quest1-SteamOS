package main

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func events(a *App) *[]map[string]any {
	var got []map[string]any
	a.sink = func(v map[string]any) { got = append(got, v) }
	return &got
}

// A stand-in for the headset's agent: a job that runs for two polls, one of them lost, then ends as asked.
func fake(t *testing.T, final string) *Agent {
	polls := 0
	lines := []string{`@plan {"steps": {"ours": 5}}`, `@step {"step": "ours", "status": "start"}`, "a line",
		`@progress {"step": "ours", "done": 1, "total": 2}`}
	mux := http.NewServeMux()
	mux.HandleFunc("/events", func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Query().Get("from") == "0" && polls == 0 {
			polls++
			fmt.Fprint(w, `{"next": 0, "total": 0, "lines": [], "state": "idle"}`)
			return
		}
		polls++
		switch polls {
		case 2:
			b, _ := json.Marshal(lines)
			fmt.Fprintf(w, `{"next": 4, "total": 4, "lines": %s, "state": "running"}`, b)
		case 3: // the headset is busy: the connection is dropped
			c, _, _ := w.(http.Hijacker).Hijack()
			c.Close()
		default:
			fmt.Fprintf(w, `{"next": 4, "total": 4, "lines": [], "state": %q}`, final)
		}
	})
	mux.HandleFunc("/update", func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(202) })
	mux.HandleFunc("/info", func(w http.ResponseWriter, r *http.Request) {
		fmt.Fprint(w, `{"error": {"message": "not enough free space"}, "result": {"id": "2-b", "boot": "x", "slot": "b"}}`)
	})
	mux.HandleFunc("/boot.img", func(w http.ResponseWriter, r *http.Request) { fmt.Fprint(w, "ANDROID!") })
	s := httptest.NewServer(mux)
	t.Cleanup(s.Close)
	return &Agent{base: s.URL}
}

func TestFollow(t *testing.T) {
	a := &App{}
	got := events(a)
	g := fake(t, "done")
	if err := a.follow(g, "/update", map[string]any{}); err != nil {
		t.Fatal(err)
	}
	var kinds []string
	for _, e := range *got {
		kinds = append(kinds, fmt.Sprint(e["type"]))
	}
	if s := strings.Join(kinds, " "); s != "plan step log progress" {
		t.Fatal(s)
	}
	out := filepath.Join(t.TempDir(), "boot.img")
	if err := g.Save("/boot.img", out); err != nil {
		t.Fatal(err)
	}
	if b, _ := os.ReadFile(out); string(b) != "ANDROID!" {
		t.Fatalf("%q", b)
	}
}

func TestFollowSaysWhy(t *testing.T) {
	a := &App{}
	events(a)
	if err := a.follow(fake(t, "failed"), "/update", map[string]any{}); err == nil || err.Error() != "not enough free space" {
		t.Fatal(err)
	}
}

// The real agent (installer/agent.py, on a file in WSL): Q1_AGENT=http://127.0.0.1:8077 Q1_JOB=/install|/update|/rollback.
// The headset's downloads go through this process's tunnels, as in the app. Its boot image goes to Q1_BOOT.
func TestRealAgent(t *testing.T) {
	base, job := os.Getenv("Q1_AGENT"), os.Getenv("Q1_JOB")
	if base == "" {
		t.Skip("no Q1_AGENT")
	}
	a := &App{}
	a.sink = func(v map[string]any) {
		if v["type"] != "progress" {
			b, _ := json.Marshal(v)
			fmt.Println(string(b))
		}
	}
	g := &Agent{base: base}
	if err := g.Wait(time.Minute); err != nil {
		t.Fatal(err)
	}
	stop := make(chan struct{})
	defer close(stop)
	for i := 0; i < 4; i++ {
		go g.Tunnel(stop)
	}
	if err := a.follow(g, job, map[string]any{"wipe": true, "logs": installLogs, "time": time.Now().Unix()}); err != nil {
		t.Fatal(err)
	}
	var in info
	if err := g.Get("/info", &in); err != nil || in.Result == nil {
		t.Fatal(err, in)
	}
	fmt.Printf("%+v %+v\n", in, *in.Result)
	if err := g.Save("/boot.img", os.Getenv("Q1_BOOT")); err != nil {
		t.Fatal(err)
	}
}
