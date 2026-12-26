# Our own tab in Steam's quick menu

Can the headset get its own tab (toggles, sliders, buttons, text) in Steam's Quick Access menu, the "quick menu" of the
gamepad UI that SteamVR shows in VR? Research of 2026-12-02: read-only on the headset (sp.js, the CEF targets, a few
read-only expressions), and Decky Loader's public source. Nothing was injected or changed on the headset yet. Tags: [H]
seen in a file or in a live read, [I] inferred, [W] from Decky's public source (GitHub, read 2026-12-02).

**Verdict: feasible, with no change to any Valve file.** The recipe is Decky Loader's: Steam already opens a CEF
remote debugging port; a small service of ours connects to it, runs a script in the Steam UI's JavaScript context, and
that script makes the quick menu's React component add one more tab to its tab list. Decky already does it on desktop
and (partly) on the Steam Frame. What is new here is the VR variant of the tab list, whose code differs from the desktop
one (section 3). The thing to prove first is how to reach the component (section 4, step 1).

## 1. What the quick menu is made of

- [H] Steam client of 2026-11 (arm64, packages 1794536281), Chrome/126.0.6478.183, V8 12.6. `steamwebhelper` runs with
  `--remote-debugging-port=8080 --remote-debugging-address=127.0.0.1 --remote-allow-origins=*`. The port opens because of
  the empty file `<Steam>/.cef-enable-remote-debugging` (Steam's own switch; it exists on the development headset, dated
  2026-11-08, left from the tests of docs/performance.md, and no `device/` script creates it: see the todo item). It listens on `127.0.0.1` only (`ss`).
- [H] The CEF targets (`curl 127.0.0.1:8080/json`): `SharedJSContext` (url `https://steamloopback.host/routes/library/home`),
  `SteamVR` (the VR main page, `vrOverlayKey=valve.steam.gamepadui.main`), and one `SteamVR - valve.steam.gamepadui.<x>`
  page per VR overlay: `bar`, `barpopup`, `tooltip`, `volumelevel`, `floatingfooter`, `frame.menu`, `keyboard`,
  `notifications`; plus empty `about:blank` / `data:text/html` pages (Decky lists them as the only closeable ones).
- [H] The React code is **not** run in the overlay pages. `window.webpackChunksteamui` and `g_PopupManager` exist only in
  `SharedJSContext`; the overlay pages only have `opener` and `SteamClient`. `g_PopupManager` lists the popups
  (`valve.steam.gamepadui.mainmenu..._uid0`, `VR_uid0`, `VRKeyboard_uid0`, `...bar...`, `...frame.menu...`,
  `VRNotificationToasts_uid0`). The QAM component renders into a popup's document through a portal
  (`createPortal(..., vr.GetRenderElement())` in the `QuickAccessMenuBrowserView` component, `vr=(0,L.Jo)({name:"QuickAccess"})`).
  So one script in `SharedJSContext` is enough, and it survives the overlays being created and destroyed.
- [H] `steamui/sp.js` (16 MB, minified; webpack runtime in `webpackChunksteamui`). Names below are the minified names of
  this build and **will change** with the next Steam update; the strings are what to search for.
  - The tab ids, an enum `qE` (also exported to other modules as `c.qE`): `Notifications=0, RemotePlayTogetherControls=1,
    VoiceChat=2, Friends=3, Settings=4, Perf=5, Help=6, Soundtrack=7, VRBatteries=8`. The state is the `MenuStore`
    (`m_eQuickAccessTab`, `SetQuickAccessTab`, `OpenQuickAccessMenu(tab, open)`).
  - Three components in one module (around byte 11,127,000 of sp.js):
    - `QuickAccessMenuBrowserView` (a `memo`; the string is the 2nd argument of a hook call inside it): the standalone
      popup, with `GetBrowserView()` and the portal. Used by the desktop gamepad UI and, [I], by the VR window.
    - `QuickAccessMenuEmbedded` (a `memo`, same string): the in-page version.
    - A plain function component (`Ye` in this build, the only one that contains `id:"QuickAccess-Menu"`): both memos
      render `jsx(Ye, {active, visible, expanded, showHeaderAndFooter, onFocusNavActivated, onFocusNavDeactivated, ...})`.
  - **The tab list is built inside `Ye`** by a hook (`ot("quick-access-menu")` in this build; it takes the VR location as an
    argument): a `useMemo` over `[cond && {key, tab, title, strTitle, panel, vrPopupSize, vrLocation, className?,
    allowInKioskMode?, eFeature?}, ...].filter(Boolean)`. Each entry: `key` = the enum, `tab` = the icon element,
    `title`/`strTitle` = localised title, `panel` = the content element, `vrLocation` and `vrPopupSize` for VR.
  - Conditions of the built-in tabs: Settings always (outside kiosk); **Perf only if `(!IsAnyVRWindow || IN_GAMESCOPE)`**
    (docs/frame-features.md: we spoof that); Notifications and Help outside kiosk; VRBatteries if `bAnyTrackedDeviceHasBattery`
    in VR; Soundtrack `vrLocation:"dashboard-bar"`. `IsAnyVRWindow` is `(0,Mt.$2)()?.IsAnyVRWindow()`.
  - **VR filtering:** in VR (`mt` true) the hook ends with `Ct.filter(t => t.vrLocation == arg)`, and `Ye` is called with
    `"quick-access-menu"`; the tab list component (`cr`) renders `rr` (one tab button), which returns `null` when
    `(0,p.Xk)()` (the "is VR" hook) is true and `tab.vrLocation != "quick-access-menu"`. **A tab we add must carry
    `vrLocation:"quick-access-menu"`**, or it shows on desktop but not in the headset.
  - `Ye` renders `cr({tabs, activeTab, vr})` (the tab buttons: `role=tablist`, ids `quickaccess_tab_<key>`) and `tt({tabs,
    activeTab, bMenuVisible})` (the panels, one visible). Both receive the same `tabs` array: adding to it in one place
    adds the button and the panel. The active tab falls back to the first tab if the saved key is not in the list.
  - Focus: Steam's own `Focusable` (`D.Z` in this build) and its field components (`N.k` row, `N.a` section, `K.y4` toggle,
    `K.Xg` ...) are what the built-in panels (e.g. the Settings tab: airplane mode toggle, "SIDELOADED STEAM" row) use;
    they give controller navigation and the Steam look. They are module exports, found by their code, not by name.

## 2. How Decky Loader does it [W]

Decky Loader (SteamDeckHomebrew/decky-loader, GPL-2.0; v3.3.1, last commit 2026-11-22) has a Python backend and a React
frontend. Its UI library `@decky/ui` (successor of `decky-frontend-lib`, LGPL-2.1; v5) holds the component and
webpack-finder helpers. We only use the **mechanism**; their code is GPL and is not copied (rewrite, credit in comments
if anything is taken, as for quest2-steamos).

1. **Injector** (`backend/decky_loader/injector.py`, itself from `steamdeck-ui-inject`). `GET http://localhost:8080/json`,
   retried while Steam starts (5 s on connection refused, 1 s on reset or timeout). The Steam UI tab is the one whose
   title is in `SHARED_CTX_NAMES = ["SharedJSContext", "Steam Shared Context presented by Valve(TM)", "Steam", "SP"]` and
   whose url contains `https://steamloopback.host/routes/` or `.../index.html` (`tab_is_gamepadui`). It opens that
   target's `webSocketDebuggerUrl` and sends `Runtime.evaluate` (`userGesture: true`, `awaitPromise`). The injected
   script is a few lines that load the frontend bundle from the loader's own HTTP server (`127.0.0.1:1337`, with an
   `X-Decky-Auth` token header; random token at each start; its static paths are the only unauthenticated ones).
2. **Surviving a UI reload** (`PluginManager.loader_reinjector` in `main.py`). It keeps the websocket open, enables the
   Page domain and listens: on `Page.domContentEventFired` it evaluates `window.deckyHasLoaded` and re-injects when it
   is missing; on `Inspector.detached` (the webhelper died or the target was replaced) it drops the socket and goes back
   to polling `/json`. A crash counter (more than 4 inside 60 s) turns the loader off, with a `fallback.js` after 3 so a
   broken injection cannot loop the Steam UI. If `deckyHasLoaded` is already set at startup (the loader restarted, the UI
   did not) it restarts Steam's web helper instead of injecting twice. (Not needed for us: our script guards itself with
   a global, `window.__q1qam?.deinit()`, the way Decky's hooks do with `__TABS_HOOK_INSTANCE`.)
3. **Reaching module-local code.** The component is not exported by its webpack module. Decky's injector reads the module
   *scope* through the debugger: `get_module_scope` walks the `[[Scopes]]` internal property of a function of the module
   (`window._deckyModuleResolverInternals.scopedObjects`) and stores the scope object, whose members are the module's
   local variables, among them the memo components. `findModuleScopeByVar(pred)` in `@decky/ui` finds the right module.
   (A plain `webpackChunksteamui.push([[id], {}, req => req.c])` gives the exports of every module, but not locals.)
4. **The tab hook** (`frontend/src/hooks/tabs.tsx`, "TabsHook for versions after the Desktop merge"):
   - `qamModule = findModuleScopeByVar(e => e?.type?.toString?.()?.includes('QuickAccessMenuBrowserView'))`, then
     `qamBrowserViewRenderer` and `qamEmbeddedRenderer` = the module's values whose `.type` source contains
     `QuickAccessMenuBrowserView` / `QuickAccessMenuEmbedded` (the two `memo` objects).
   - `afterPatch(renderer, 'type', createReactTreePatcher([tree => findInReactTree(tree, n => n?.props?.onFocusNavDeactivated)], (args, ret) => { const tabs = findInReactTree(ret, x => x?.props?.tabs); this.render(tabs.props.tabs, args[0].visible); return ret }))`:
     it wraps the memo's inner render function, looks in the returned element tree for the node with a `tabs` prop and
     **pushes entries into that array in place**.
   - `render(existingTabs, visible)`: counts entries with `decky: true`; if all are there it only updates their
     visibility; else it pushes `{key: id, title, tab: icon, decky: true, initialVisibility, panel}` where `panel` is
     `<ErrorBoundary><QuickAccessVisibleStateProvider tab={tab}>{content}</...></ErrorBoundary>`.
   - "Patch already rendered": it finds the fiber whose `elementType` is the renderer in the React root
     (`getReactRoot(document.getElementById('root'))`), and sets `fiber.type = fiber.elementType.type` (and the
     alternate's), because React had cached the unpatched function on the fiber; the next render then runs the patch.
   - Decky has **one** tab ("Decky", a plug icon, key `QuickAccessTab.Decky`) holding a list of plugins (panels made of
     `PanelSection`, `PanelSectionRow`, `ToggleField`, `SliderField`, `ButtonItem`, `DropdownItem`, `Focusable`, ...),
     not one tab per plugin. `definePlugin(() => ({name, titleView, content, icon, onDismount}))` is the plugin shape.
   - `hooks/vr-dashboard-bar.tsx` shows Decky already targets the Steam Frame's VR UI: it patches the VR bar
     (`findVar(e => e?.type?.toString()?.includes('vrLocation==`dashboard-bar`'))`) to add a button. Its own comment says
     patching an already rendered bar does not work there.
5. **Components** (`@decky/ui`): the Steam gamepad UI's own components found at load time by their source text or
   property names (`findModuleExport` / `findModuleChild` over the webpack cache), so a plugin looks native. No Steam file
   is touched; a Steam update that renames things breaks a finder until it is updated (the library's advice: after an
   update, `Object.entries(DFL)` shows which exports came out `undefined`).

Decky is **not** installed on the headset and would not work as is: the backend assumes SteamOS desktop paths,
systemd units and an x86 Steam, and its VR bar/QAM path is unproven on the Frame. Its value is the mechanism.

## 3. What differs on this build, and what that changes

- [H] In **this** sp.js the tab array is created inside the plain function `Ye` (hook `ot`), not in the two memo
  components. Decky's tabs.tsx looks for `props.tabs` in the **return value of the memo's render function**, which only
  holds `<Ye .../>` (props `active`, `visible`, `onFocusNavDeactivated`, ... no `tabs`). So Decky's hook as written
  [I] would find nothing here (its `findInReactTree(ret, x => x?.props?.tabs)` returns undefined and throws), unless Valve's
  desktop build differs from the arm64/Frame one. Valve moved the list into `Ye` + a hook at some point; to be checked
  on the headset with a read-only probe (section 4, step 1). `onFocusNavDeactivated` is in both, so their first finder
  would still match `Ye`'s element.
- Consequence for us: patch **`Ye`'s output**, not the memo's. Two ways, in order of preference:
  1. *Wrap the element's type.* Patch the memo's `.type` (reachable as above); in its output find the element whose
     `type` source contains `QuickAccess-Menu` (that is `Ye`) and replace `el.type` by our wrapper component
     `W(props) { const ret = Ye(props); /* find node with props.tabs in ret, push our tab */ return ret }`. `Ye` uses
     hooks, so `W` must call it as a component in render (it does: `W` is a component; `Ye(props)` inside is fine as long as
     hook order is stable, and it is, since `W` is always the same function). Safer: `jsx(Ye, props)` as a *child* does not
     work (the child's output is not reachable), so call it directly and patch its returned tree.
  2. *Patch from the fiber, no module scope.* Find the mounted fiber of `Ye` (from the DOM node `#QuickAccess-Menu` in the
     popup's document, `node[__reactFiber$...]`, then `.return` until `type.toString()` contains `QuickAccess-Menu`) and set
     `fiber.type` and `fiber.alternate.type` to the wrapper. Only affects that mounted instance (a remount goes back to the
     original), so re-apply on mount; works with no debugger-scope access, but only when the menu is rendered.
- [I] Because the list is a `useMemo` result, pushing into it in place changes the memoised array (it is the same object
  on later renders). Decky's `render` counts its own entries first, to not push twice; do the same, or build a new
  array in the wrapper (`ret.props.children...` is rebuilt per render anyway, so better: clone `tabs` in the wrapper and
  pass the clone to `cr` and `tt` through `props.tabs`).
- Tab entry for VR: `{key: 100 (a number that is not in the enum), tab: <icon element>, title: <div>Quest 1</div>,
  strTitle: "Quest 1", panel: <our panel>, vrPopupSize: "fit-content", vrLocation: "quick-access-menu"}`. Do not use a
  key of the enum: `OpenQuickAccessMenu(key)` and `m_eQuickAccessTab` take any number, so opening our tab from code works
  (`MenuStore.OpenQuickAccessMenu(100)`).
- The panel's content is React elements made of Steam's own components (found like Decky's, by source text), or plain
  elements with Steam's CSS classes (minified hashed names, move with each update: avoid). In VR, input is the laser
  pointer and the controller's focus navigation: components must be `Focusable` ones, so use Steam's.

## 4. Proposed approach for our tab

**Where our code lives.** Everything is ours and outside Steam's files:

- `src/q1qam/` (new): `inject.js` (the in-UI script: finds the component, patches, renders our panel), and
  `q1qamd` (a small Python or C service; Python is already on Holo and `/root/cdp.py` is its seed): the injector.
- `q1-qam.service` (user or system unit, ordered after `steam.service`, installed by a `device/holo-*.sh` script like
  `q1-perfhud.service`; restart-on-failure; nice 19).
- A **local HTTP service** for the elements to talk to the system: the injected script runs inside
  `https://steamloopback.host` and can `fetch('http://127.0.0.1:<port>/...')` ([I]: CORS and mixed-content rules to check:
  steamloopback is https, loopback http is "potentially trustworthy" in Chrome so mixed content passes; the service
  answers with `Access-Control-Allow-Origin: https://steamloopback.host` and requires a token, see risks). It can be the
  same process as the injector (one daemon, one port: `GET /state`, `POST /set {key,value}`, SSE or polling for live
  values). It then drives what already exists: files and flags in `/tmp` created as `steamos`, `q1-steamos-manager`
  on D-Bus (GPU clock), `quest1-frame`, brightness, the tracking settings. Alternatives: D-Bus from the injector only
  (script calls `fetch` to the daemon anyway, no D-Bus in a page), or `SteamClient` calls that already exist
  (`SteamClient.System`, `SteamClient.Settings`): free, but only for what Steam offers.

**How it survives.**
- Steam UI reload / Steam restart: the daemon follows Decky's loop (section 2.2): poll `/json`, pick the target by title
  and url, keep the websocket, `Page.enable`, re-inject on `Page.domContentEventFired` when `window.__q1qam` is
  missing, go back to polling on `Inspector.detached`. Never close or create targets (Decky: "really likes to crash
  Steam"). Use `Page.addScriptToEvaluateOnNewDocument` only if the late injection proves visible as a flash of a tab-less
  menu (it must run before the menu's first render for the "patch before mount" path).
- Overlay pages come and go but the code runs in SharedJSContext: nothing to redo per overlay.
- Steam update: the finders are by source text (`QuickAccess-Menu`, `QuickAccessMenuBrowserView`, `vrLocation`,
  `props.tabs`), not by minified names. The script verifies its finders at injection, logs which one failed and shows
  nothing rather than breaking the menu (wrap the patch in a try/catch and an error boundary; `afterPatch` returns the
  original `ret` on exception). A line in the service log per boot: "found QAM: yes/no, tab added: yes/no".
- Debug port stays Steam's own: our unit should not depend on `.cef-enable-remote-debugging` being left over from a
  test; `device/` should create it (as `steamos`) explicitly. Todo.

**Cost.** The injection is one `Runtime.evaluate` of a few KB at Steam start and a websocket that idles; the tab adds one
button and, only when selected, its panel. The VR UI is the GPU/CPU-sensitive part (docs/performance.md, steam-gpu.md):
keep the panel small, no animation, no polling faster than 1 Hz and only while our panel is visible (Decky passes a
`QuickAccessVisibleState` for this: set it from `props.visible`). Measure the VR menu's frame cost before and after.

**Risks.**
- Steam updates move the structure (section 3 shows it already moved once relative to Decky): the in-page finders are
  the maintenance cost; a regression test is "the tab shows" on the headset after each Steam update (checks list in
  AGENTS.md section 8: the layer's hooks are checked there too). A Decky release adapting to a Steam change is a free hint.
- The debug port gives full control of the Steam UI (and, through `SteamClient`, of Steam) to any process on the
  headset: it is 127.0.0.1 only and `--remote-allow-origins=*` is Steam's own default. Same-user processes were already
  trusted (Steam, root services); no new exposure unless our HTTP service listens on more than loopback: bind
  `127.0.0.1`, token in a file readable by `steamos`, passed to the page by the injector (Decky: `X-Decky-Auth`).
- Our service must never run elements that can hang the headset (AGENTS.md section 2: modem, `fw_init`, trace buffers,
  panels without anyone wearing it...). The panel offers only safe, reversible settings and the daemon whitelists keys.
- Valve's terms: nothing of Valve's is patched or redistributed; we read their JS in memory at runtime, like Decky. The
  repository holds only our script and the finders' search strings.
- A script error in the page must not blank the VR menu: error boundary around our panel; `try/catch` around the patch.

**Next concrete steps (prototype, by the main session).**
1. Read-only probe in `SharedJSContext` through `/root/cdp.py`: get the webpack require (`webpackChunksteamui.push(
   [[Symbol()], {}, r => { window.__q1req = r }])`, a standard, harmless call that Decky and every plugin makes), find the
   module whose source contains `QuickAccessMenuBrowserView`, list its exports; check with a React fiber walk from
   `#root`'s fiber (and from the popup `VR_uid0`'s document if the root is elsewhere) that the QAM fiber exists in VR and
   where (`elementType.type` toString contains `QuickAccessMenuBrowserView`), and with the menu open (one worn press, or
   `MenuStore.OpenQuickAccessMenu(4, true)` through CDP on the headset). Outcome: which route of section 3 works.
2. Throwaway injection of a tab "Q1" with a static text and one toggle, from a file under `/tmp`, panels at minimum
   brightness while nobody wears it (AGENTS.md section 2/6: `QUEST1_IGNORE_PROX=1` drop-in), snapshot to see the tab,
   click it with the controller (worn check) or by `OpenQuickAccessMenu(100)`. Check the tab survives closing and
   reopening the menu, `quest1-frame restart` (SteamVR only) and `systemctl restart steam`.
3. The daemon: `q1qamd` with the reinjection loop, one HTTP endpoint, a whitelist of two settings; a `device/` script
   installs script, unit and the debug-port file; test a Steam restart during the loop.
4. Panel components from Steam's own library (find by source text: `ToggleField`, `SliderField`, `ButtonItem`, `PanelSection`,
   `Focusable`), written once as a tiny local library (`src/q1qam/ui.js`) with the finders' failures reported.
5. Then the first real settings (candidates, then in docs/todo.md: brightness/panel tint, the stream's options, tracking and
   boundary toggles, memory and GPU clock shortcuts).

If step 1 shows the QAM is not reachable in VR (for example, the VR menu is built from a different bundle), the fallback is
our own SteamVR overlay with a UI of ours (the `q1perfhud` / `q1marker` pattern), without Steam's look.

## 5. First tab built, 2026-12-04 (src/q1qam, device/holo-qam.sh)

An "Oculus Quest" tab (Oculus logo icon; panel: one button "Hand tracking" / "Controllers" and a "Now: ..." line) is
injected by `q1qamd` (Python, user steamos, unit `q1-qam.service`) running `inject.js` in SharedJSContext. Tested on the
headset by hand (daemon started by hand, unit not enabled): the tab `quickaccess_tab_100` is in the DOM of the VR
quick menu popup, the panel renders, the button writes `/tmp/quest1-hands-request`, the "Now:" line follows
`/tmp/quest1-hands-mode`. What the probe found, which differs from section 3:
- [H] In VR the menu is not rendered by the two memos (`QuickAccessMenuBrowserView/Embedded`). It is
  `jsx(<module>.DT, {vr:true, active:true, visible:true, showHeaderAndFooter:false})`, the `popupContents` of the
  dashboard bar's quick menu button (a function local to the bar's module, strings `VRDashboard_QuickAccessMenu` and
  `popupContents`); `DT` is `Ye`, exported by a read-only webpack getter, so it cannot be replaced there. The popup's
  contents (and so `Ye`) exist only while the popup is open (it lives in the `barpopup` overlay's document).
  `MenuStore.OpenQuickAccessMenu` does nothing in VR (`OpenSideMenu` returns at once when `IsAnyVRWindow()`).
- Route used: swap `fiber.type` of the button (found by those two strings, on the React root of SharedJSContext,
  both alternates) for a wrapper that retypes the `Ye` element it returns to our `Q1QAMMenu`, which calls `Ye` and
  pushes the tab (key 100, `vrLocation:"quick-access-menu"`) into the `tabs` prop of the tree it returns. Works with
  no debugger scope. A re-scan every 10 s (q1qamd) catches a button mounted later (SteamVR restarted); a restarted
  q1qamd has a new token, which the check notices and re-injects.
- Steam's own components are found by how the built-in tabs use them (regexes on the module's source: Focusable
  `id:"QuickAccess-Menu"`, section/row `title:..,children:[..]`, button row `bottomSeparator` of "SIDELOADED STEAM"),
  module ids read from the `var X=t(id)` of that source.
- Icon: tab icons are 24 px boxes with 12 px vertical margins in a 48 px button; ours had no margin and sat at the top
  (user-reported). Fixed with `height:24px; margin:12px 10px`, checked by `getBoundingClientRect` (same y as the others).
- Worn check still needed: laser-pointer click on the tab and the button, the look of the panel.

## 6. Power LED section, tab icon fix (2026-12-04)

- The tab has a second section, "Override Power LED" (docs/power-led.md): a Steam toggle, and when on the effect, colours,
  speed, dimmest level, brightness, load source. Steam's dropdown (`rgOptions`/`onValueSelected`, module of the downloads
  page) throws `Cannot read properties of null (reading 'styles')` outside its own page, so the choices are Steam's
  slider (the Perf tab's frame-rate one, found by that string) with `renderValue` showing the option name. The toggle
  is found like the Settings tab's airplane-mode one. Each control sits in its own error boundary.
- Icon: a worn test showed the text "Q1" (the placeholder used when the daemon has no icon) and it was not centred.
  Now q1qamd makes the icon itself into its runtime directory (mkicon.py, from the user's SteamVR files) when
  `/usr/local/share/q1qam/icon.png` is missing; mkicon trims the empty margins; the placeholder is an SVG ring in the
  same 30x24 box. Geometry checked in the DOM against the neighbouring tabs: the 24 px band starts at the same y
  (987.3) for tabs 4, 5 and 100 and the box is centred horizontally in the 50 px button.

## 7. Worn feedback, 2026-12-04 (tab now: header, one hands button, LED preview)

- Header: Steam's tabs have a localised title component (`ve({locId})`, the class of "Quick Settings", "Performance"...). Our
  entry now reuses the type of another tab's `title` element with `locId: "Oculus Quest"` (the text shows as is), so it
  gets the same wrapper class (`_34nl5...` in this build) as the others (checked in the popup's DOM).
- Hands: the whole section is gone. The only control is Steam's `DialogButton` (secondary; found as the export of the
  module whose source has `"DialogButton"`, `"_DialogLayout"`, `"Secondary"`), "Switch to Hand Tracking" /
  "Switch to Controllers" from `/tmp/quest1-hands-mode`, drawn only when hand tracking is on and `handAutoSwitch` is off.
- LED: a 14 px dot with the power LED's colour (q1qamd `GET /led/color`: the 3 sysfs brightnesses scaled so the
  brightest channel is full). Polled at 4 Hz only while the LED section is mounted, state set only when the colour
  changes, no transition or shadow. The hands state is polled every 2 s while mounted and set only on change.
- Icon centring, measured with the logo present: tab 100's icon box y=987.34, h=23.996; tab 4's y=987.34, h=23.99.

## The injector's upkeep (2026-12-22)

From the review of the whole repository: the script kept every tab list it had patched, one a render, for as long as Steam's
page lived (now the last 8); a partial injection counted as a success and was not tried again soon; and an answer of
CEF's without the expected key ended the injector's thread, so the tab was gone after the next restart of Steam's page.

## Steam's UI as ES modules: the finders without webpack (2026-12-18, issue #113)

The tab was gone (user, 2026-12-18). The Steam client installed at the restart of 2026-12-17 00:39 (a beta; updates are
installed at restart since #108) has a new UI build: no `sp.js` and no webpack. It is `library.js` and ~60 `chunk~*.js`
files, native ES modules that `import` each other (Vite: `__vite__mapDeps`, `import{a as B,...}from"./chunk~...js?contenthash=..."`).
`window.webpackChunksteamui` is undefined, so `inject.js` stopped at its first line. q1qamd kept connecting and
injecting, but the menu stayed as Valve made it.

What changed in the code, read on the headset:
- The quick menu's code is in one chunk (`chunk~5ad53110ba.js`, 9.5 MB). Its strings are the same, but written as
  template literals: `id:\`QuickAccess-Menu\``, `A(\`#QuickAccess_Tab_Perf_LimitFrameRate\`)`.
- Components are local identifiers, not `module.export` pairs. Most of them are imported from other chunks: the
  Focusable (`B`), the clickable row, the toggle, the slider, and the DialogButton (an export of another chunk).
- React and the JSX runtime are CommonJS modules bundled as functions: `q=n(kee())`, `Y=$me()`.
- The Section (`function rC(e){...className:r_t`) and the Row (`iC=due(o_t)`, a factory imported from elsewhere) are
  local to the module.
- The menu's component and its two memos are not exported: a dynamic `import()` of the chunk gives 149 exports, and
  none of them.

`inject.js` now has two finders behind one result, chosen by whether `window.webpackChunksteamui` exists. The old one
is kept for clients still on webpack. The new one (`findModules`):
1. Reads the loaded chunks' text (`performance` lists their URLs; they come from the cache) and takes the one with the
   menu's strings.
2. Parses that chunk's import statements into "local name -> chunk, export name".
3. Gets a component by importing that chunk again. A module already loaded is the same instance, so it is Steam's own
   component.
4. Gets React and the JSX runtime by calling their bundled `require` function.
5. Rebuilds the Section as a div with its class string, and the Row by calling the imported factory with its class
   string.
6. Finds the DialogButton among the exports of the chunks that have its class names.

The menu's component is found when it is first rendered: in the VR bar button's `popupContents` element, or on a fiber.
It is the function whose source makes `id:"QuickAccess-Menu"`. The memos are found on their fibers in the same way.
The patch itself was already made on React's fibers, so it did not change. The script now reads ~30 MB of chunks
before it injects, so q1qamd waits up to 30 s for it (15 before).

Checked on the headset: `found QAM: yes (modules), menu true, button true, led ui true, dialog button true, swapped 3`,
and the user saw the tab again with its controls. Test: `src/q1qam/test_inject.js` (run by
`tests/test_q1qam_inject.py`, needs Node.js). It runs the real `inject.js` in a vm against made-up chunks of the same
shapes, nothing of Valve's. It fails with the old script ("Cannot read properties of undefined (reading 'push')").

## The tab a minute late after a Steam start (2026-12-23)

At 2 of 5 Steam starts in the log the first try came while Steam's UI was still loading: "found QAM: no (module, 45 chunks)", of ~60.
q1qamd then waited a minute before the next one (a try reads 16 MB, and after a Steam update that moved something it would never
succeed). Now it looks at the number of chunks loaded, which costs nothing: more of them, it tries again within 10 s; the same, once
a minute as before (`inject_due`, `tests/test_q1qam_retry.py`).

## The button missing with the automatic switch off (2026-12-23)

"Switch to Hand Tracking" shows while hand tracking is on and its automatic switch off. Hand tracking being on by default since that
day, SteamVR no longer writes `handTracking` to `steamvr.vrsettings` (it writes what differs from the driver's
`default.vrsettings`), and q1qamd read a missing setting as off. It now reads the driver's defaults under the user's file
(`tests/test_q1qam_settings.py`).

## The controllers' block, for some hours (2026-12-23, issue #167)
The paired Touch controllers were listed under the hands button, served by q1qamd's `/controllers`. Removed the same day: the
owner wants them in the VR settings, on the "Oculus Quest" page (docs/controller-pairing.md, "The controllers on the "Oculus
Quest" page").

## 2026-12-26: the LED's last change, and what `deinit` keeps (read in the code)

- A slider of the LED's page sends its value 300 ms after it last moved. Closing the menu within these 300 ms cancelled it: the LED stayed on
  the value before. What is held back is now sent as the page goes.
- `S.swapped`, the list of what `deinit` puts back, got a new entry each time that Steam mounted the menu again, and none ever left: each
  kept a page that is gone in memory. `rescan` now keeps only those it still finds.

Both have a test in `src/q1qam/test_inject.js` (51 entries after 50 menus before, 1 now). Not tried in Steam's client.
