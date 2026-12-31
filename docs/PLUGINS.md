# WebAssembly Plugins (`schema = 2`)

Switchblade runs sandboxed WebAssembly 2.0 plugins written in Blood (or any language targeting the
`plugin_abi = 1` CBOR ABI) inside an embedded, pure-Blood, fuel-metered interpreter (`libs/bwasm/`) with no JIT and
no WebView. One `plugin.wasm` runs on macOS, Linux, and Windows.

Tier 0 `schema = 1` manifests (`url`, `argv`, `applescript`, `prompt`) continue to work unchanged;
see [EXTENSIONS.md](EXTENSIONS.md).

## Quick start

Scaffold a new plugin, build it, and install it with the `switchblade ext` CLI:

```sh
switchblade ext new hello-demo --dir ./plugins
bash scripts/build-plugin.sh ./plugins/hello-demo
switchblade ext install ./plugins/hello-demo
```

Or build and install one of the included plugins (or a GitHub release carrying
`switchblade.toml` and its `.wasm` asset):

```sh
bash scripts/build-plugin.sh plugins/uuid
switchblade ext install plugins/uuid
switchblade ext install github:owner/repo          # latest release
switchblade ext install github:owner/repo@v0.1.0   # pinned release tag
```

`ext install` strictly validates `switchblade.toml`, compiles the `.wasm` module under the host's
memory and engine limits without executing it, prints a permission summary (flagging any `http://`
host as `plaintext/LAN`), and prompts for confirmation in an interactive terminal. Pass `--yes`
(or `-y`) to approve non-interactively. On macOS, if `switchblade` is not on your `PATH` (for
example after installing from the disk image or zip), run
`/Applications/Switchblade.app/Contents/MacOS/switchblade` instead.

For an update, `ext install` also lists the permissions that the installed version does not have. A running Switchblade
loads the new version at once. After `ext remove`, it closes the instances, the schedule and the menu bar item.

Building a plugin requires `wasm-ld` (from LLVM/LLD) alongside the pinned Blood toolchain
(`scripts/toolchain.sh`). Pass `-o <output.wasm>` to change the output path or `--dev` for a debug
build. End users
only need `switchblade.toml` and `plugin.wasm`.

Manage, validate, or inspect installed plugins:

```sh
switchblade ext list
switchblade ext validate plugins/uuid
switchblade ext logs uuid
switchblade ext remove uuid            # remove installed files and switches, keep stored data
switchblade ext remove uuid --purge    # also delete KV, secrets, and log files
```

Included plugins:

| Plugin | Commands | Demonstrates |
| --- | --- | --- |
| `plugins/coin-flip` | `flip` (`no-view`) | Minimal `pub fn run()` using `std.sys.Random`, `plugin.Clipboard`, `plugin.Notify` |
| `plugins/uuid` | `paste` (`no-view`), `generate` (`view`), `inline` (`inline`) | `std.Uuid.v4()`, gesture-gated paste, host-filtered list, inline Root search, `plugin.Store` |
| `plugins/hackernews` | `top` (`view`), widget `top-story` | Live `plugin.Http` search with cancel, `std.json`, split-pane list, Root widget card |
| `plugins/github` | `prs` (`view`) | Host-injected `Authorization` secret header, masked `FormField.Secret`, `Back` |
| `plugins/next-event` | `next` (`view`) | `plugin.Calendar`, `interval`, `menu_bar`, `MenuBarView` with a link row |
| `plugins/change-case` | `change-case` (`view`), 21 `convert-*` (`no-view`) | Selection with clipboard fallback, pinned and recent rows, `plugin.Budget` checks |
| `plugins/json-format` | `format`, `lines`, `to-value`, `show-selection` (`view`), `format-clipboard`, `format-selection` (`no-view`) | `TextArea` form, detail view, `Back`, `plugin.Budget` checks |
| `plugins/lorem-ipsum` | `paragraphs`, `sentences`, `words` (`no-view`) | Command argument, random bytes read in blocks |
| `plugins/password-generator` | `generate` (`view`), `copy` (`no-view`) | Concealed clipboard write, remembered form values |
| `plugins/svgl` | `search`, `request` (`view`), `setup-registry` (`no-view`) | Large `plugin.Http` response read in steps with `Budget.yield_now()`, `Grid` view with SVG previews |

## Community plugins

Community plugins are maintained by third parties and are not reviewed or audited by Anomaly.
Review a plugin's repository and the permission summary printed by `ext install` before approving
it (see [Current limits](#current-limits)).

| Plugin | Description | Install |
| --- | --- | --- |
| [No as a Service](https://github.com/matholamew/switchblade-no-as-a-service) | Get a random reason to say no. | `switchblade ext install github:matholamew/switchblade-no-as-a-service` |
| [Unicode Symbols](https://github.com/bojanstef/switchblade-unicode) | Offline fuzzy search for all 40,510 Unicode 17.0 characters. | `switchblade ext install github:bojanstef/switchblade-unicode` |

Browse more on GitHub under the [`switchblade-plugin`](https://github.com/topics/switchblade-plugin)
topic. To share a plugin, tag your repository with `switchblade-plugin`, or
[open an issue](https://github.com/anomalyco/switchblade/issues) with the repository link and a
one-line description to list it here.

## Writing a plugin

Plugins depend only on `plugin` (`libs/plugin/`; no `ffi` block and no `@export` boilerplate). Time, randomness,
and logging use Blood's standard services directly (`std.sys.Clock`, `std.sys.Random`, `std.Log`);
launcher capabilities live in `plugin.Http`, `plugin.Clipboard`, `plugin.Store`, `plugin.Secrets`,
`plugin.Notify`, `plugin.Shell`, `plugin.System`, `plugin.Calendar`, `plugin.Timer`, and `plugin.Budget`.

`scripts/build-plugin.sh` stages `libs/plugin/` and the guest runtime `plugins/wasm/`
(`plugin.wasm.Live`) and generates the WebAssembly ABI v1 entry shim automatically around one of
three shapes:

- **Instant command:** `pub fn run()` (or `pub fn run(ctx: plugin.InitContext)`)
- **Stateless search:** `pub fn search(query: str) -> plugin.View` (optional `pub fn on_action(id: str, item_id: str)`)
- **Stateful plugin:** `pub struct State`, `pub fn on(mut s: State, ev: plugin.Event)`, and `pub fn draw(s: State) -> plugin.View` (optional `pub fn init(ctx: plugin.InitContext) -> State`; when `init` is defined, it replaces the initial `Event.Launch` call to `on`, so read `trigger`, `selection`, and `now_ms` from `ctx` and run startup work inside `init`)

```blood
namespace coin_flip

pub fn run() needs { std.sys.Random, plugin.Clipboard, plugin.Notify } fails { std.os.Errno, plugin.Error } {
    let word = if std.rand.below(2)? == 0 { "Heads" } else { "Tails" }
    plugin.Clipboard.copy(word)?
    plugin.Notify.toast("Flipped $word (copied)")
}
```

## Manifest (`switchblade.toml`)

```toml
schema = 2
abi = 1
slug = "hackernews"
title = "Hacker News"
version = "0.1.0"
icon = "newspaper"
tint = "amber"
wasm = "plugin.wasm"

[budget]
memory_mb = 16              # 16..=64 (default 16)

[capabilities]
http = ["hn.algolia.com"]   # HTTPS exact host or single-label *.example.com; explicit http://host:port for LAN
clipboard = "write"         # "none" | "write" | "read_write"
store = false               # scoped ordered KV (4 MiB, atomic CAS)
secrets = false             # scoped private 0600 secret store + outbound HTTP header injection
notify = true               # attributed footer/HUD toasts
open = ["https://"]         # allowlisted outbound URL schemes (file:/javascript:/data: always blocked)
selection = false           # receive selected text on command launch and on user actions
calendar = false            # read calendars and events (macOS; never writes)
frontmost_app = false       # read the bundle ID and name of the app in front
open_apps = []              # exact bundle IDs that the plugin may open, at most 32
sensitive = false           # omit from launch history and frecency

[[commands]]
name = "top"
title = "Hacker News"
mode = "view"               # "view" | "no-view" | "inline"
keywords = ["hn", "news"]
interval = "15m"            # optional: also run in the background, "1m" to "7d" (m, h or d)
menu_bar = true             # optional: can own a menu bar item (macOS); needs interval

[[preferences]]             # optional, at most 32
name = "topic"              # unique [a-z0-9][a-z0-9_-]*
title = "Topic"             # optional (defaults to pretty-printed name)
type = "text"               # "text" | "password" | "checkbox" | "dropdown"
required = true             # open the form before the first run (default false)
placeholder = "science"     # text and password only

[[widgets]]                 # optional; schema = 2 also allows widget-only manifests
name = "top-story"          # unique [a-z0-9][a-z0-9_-]*
title = "Hacker News"       # optional (defaults to pretty-printed name)
refresh_s = 300             # seconds between refreshes, minimum 60 (default 300)

[hooks]                     # optional; opt-in panel lifecycle hooks (hook-only manifests allowed)
on_show = false             # receive Event.PanelShow { mode } once when the panel opens
on_hide = false             # receive Event.PanelHide { mode } once before the panel hides
```

### Inline Root search (`mode = "inline"`) and widgets (`[[widgets]]`)

- **Inline Root search:** A `schema = 2` WASM command with `mode = "inline"` is omitted as a static
  Root row (while staying toggleable in Settings › Extensions). On non-empty Root queries, Switchblade
  debounces for 120 ms, lazily spawns the plugin with `Trigger.Inline { name }`, sends
  `Event.Query { text, composing: false }`, and merges `View.Inline` items (up to 5 per provider,
  10 total across up to 8 active providers). Non-`fallback_only` items insert ahead of fallback rows;
  `fallback_only = true` items append only when there are zero non-fallback regular rows. `Return`
  runs the first non-destructive action, `⌘K` lists all item actions, and `Tab` applies a non-empty
  `completion`. Inline instances close and zero their memory when the panel hides.
- **Root widget strip:** Each `[[widgets]]` entry on an enabled `schema = 2` pack is refreshed while
  the panel is live and visible using `Trigger.Widget { name }` (at most once per `refresh_s`,
  minimum 60 s). The host caches the returned `View.Widget(WidgetCard)`, closes the instance as soon
  as no HTTP requests remain in flight, and appends cached cards to the empty Root widget strip up to
  the 3-card strip limit. Activating a card with a non-empty `command` launches
  `ext:<slug>/<command>` with `arg`. The command must be a WASM command.

### Background refresh (`interval`)

A `view` or `no-view` command with an `interval` also runs with `Trigger.Schedule { name }` while the panel is closed.
The host makes a new instance for each run, and closes it when no request is in flight. Keep results in `plugin.Store`.

- **Limits:** each event has the normal fuel budget. A run stops after 30 seconds or 64 events. At most 4 runs are
  active at the same time, and one command never has two. At most 32 commands have a schedule.
- **Errors:** after a trap, a time limit or an error, the delay doubles for each failure in a row, up to one day. The
  next good run brings back the interval. The reason is in `switchblade ext logs <slug>`.
- **Refused calls:** the clipboard, the selection, the frontmost app, toasts, opening URLs or apps, and closing the
  panel. The host does not read these facts for a background run.
- **Pauses:** no run starts while the panel is open, while the computer sleeps, while the same command is open, or
  while a required preference has no value.
- **Switch:** `ext install` shows the interval. The user turns the refresh off in Settings › Extensions › Background
  Refresh, or adds `ext:<slug>/<name>#background` to the `extensions.disabled` config key. To disable or remove the
  extension also stops its runs. Demo mode starts no runs.

### Menu bar item (`menu_bar = true`)

After each good background run, the host draws the view `SLOT_MAIN`. When the plugin returns `View.MenuBar(MenuBarView)`,
the host shows its `title`, `icon` (an SF Symbol name) and up to 16 `items` in a native menu. Another view keeps the old
content.

- An item has one target: `.None` (text only), `.Command { name, arg }` (a WASM command of the same extension) or
  `.OpenUrl { url }` (a scheme from `open`). The host runs the target itself, thus no plugin instance stays open.
- A click on a menu that the plugin redrew after the menu opened starts nothing.
- The host cuts the title at 60 bytes and each item at 120 bytes. An `arg` over 1 KiB or a URL over 4 KiB makes the
  item text only. It adds Refresh Now and Remove from Menu Bar.
- The item is off until the user turns on Settings › Extensions › Show in Menu Bar, or adds `ext:<slug>/<name>` to the
  `extensions.menu_bar` config key. At most 8 items show at the same time.
- Only macOS has these items. On other computers the background refresh runs, but nothing shows.

### Preferences (`[[preferences]]`)

The host draws the form, checks the values and keeps them. The plugin only reads them.

| Type | Value in `InitContext.settings` | Keys |
| --- | --- | --- |
| `text` | The text: one line, at most 4096 bytes | `placeholder`, `default` (string) |
| `password` | None. Read `plugin.Secrets.get("pref.<name>")`, or use that key as `secret_key` | `placeholder`; needs `secrets = true`; no `default` |
| `checkbox` | `true` or `false` | `default` (boolean) |
| `dropdown` | One of `options` | `options` (1–64), `labels` (one for each option), `default` |

- The user opens the form with `⌘K` › Extension Preferences on a command, in a plugin view, or on a row in
  Settings › Extensions. If a required preference has no value, the form opens before the command runs, and Save & Run
  starts the command. Inline search and widgets wait until the value is there.
- Passwords stay in the `0600` secret store. All other values are in `plugin-<slug>.prefs`, which is also `0600`.
- A saved change closes the running instances of the plugin, so the next run starts with the new values. This is also
  true for `ext prefs`, which sends the change to the running app.
- `ext remove --purge` and Reset Plugin Data also delete the preferences.

```sh
switchblade ext prefs hackernews                      # list; a password shows only (set) or (not set)
switchblade ext prefs hackernews get topic --json
switchblade ext prefs hackernews set topic science
printf '%s' "$TOKEN" | switchblade ext prefs hackernews set token --stdin
switchblade ext prefs hackernews reset topic          # no name: reset all
```

### Calendar and system facts

These calls are read-only, and the host checks the capability on each call.

| Service call | Capability | Rule |
| --- | --- | --- |
| `plugin.Calendar.calendars()` | `calendar` | Answers with `Event.CalendarsDone`. |
| `plugin.Calendar.events(query)` | `calendar` | Answers with `Event.CalendarEventsDone`. |
| `plugin.System.frontmost_app()` | `frontmost_app` | Works in each turn. |
| `plugin.System.selected_text()` | `selection` | Only during a user gesture, at most 64 KiB. |
| `plugin.System.open_app(bundle_id)` | `open_apps` | Only during a user gesture, and only for a listed bundle ID. |

`CalendarQuery` reads each event that touches `[from_s, to_s)`. The range is at most 366 days, `limit` is 1–500
(default 100), and `calendar_ids` holds at most 64 IDs (empty reads all calendars). One plugin can have 4 calendar
reads in flight; all instances of one extension share this limit. `truncated = true` tells you that `limit` or the 256 KiB answer limit cut the list. An event has an
`id` (the same for each repeat, so join it with `start_s`), title, start, end, UTC offsets, all-day flag, location, meeting URL, status, your response and calendar ID. It has no
notes and no attendees.

The calendar works on macOS only. On other computers, the answer is an error of kind `Unavailable`. When the user did
not permit calendar access, the kind is `Denied`. macOS asks for the permission only when the read starts from a user
gesture, such as a command launch.

These calls are additions to `plugin_abi = 1`: a plugin that does not use them needs no rebuild. An older Switchblade
rejects a manifest with an unknown capability only in `ext validate` and `ext install`, and it answers an unknown call
with an error.

### Panel lifecycle hooks (`[hooks]`)

A `schema = 2` plugin can opt in to panel visibility events even when its own view is not open.
Both flags default to `false`, and `switchblade ext install` lists opted-in hooks in the permission
summary. Disabled packs are skipped (and pruned immediately when switched off while visible).

- **`on_show = true`:** Spawns the plugin with `Trigger.Lifecycle` and sends
  `Event.PanelShow { mode }` once when the panel opens, where `mode` is the active view name
  (such as `"root"` or `"clipboard"`). Navigating inside the panel does not start another pair.
  An `on_show`-only plugin closes immediately once it has no pending timers or yields.
- **`on_hide = true`:** Sends `Event.PanelHide { mode }` once right before the panel hides
  (Escape, closing command, hotkey toggle, or focus loss). When `on_show` is also enabled, the
  same instance stays alive while the panel is visible so in-memory state and timers carry across
  the pair; after `PanelHide`, the host flushes logs and closes and zeros the instance.
- **Budgets and isolation:** Each hook turn is capped at 500,000 fuel (vs. 5,000,000 for
  interactive commands), up to 8 hook plugins per transition, with a 10 ms total wall-clock budget
  across plugins. When no pack declares `[hooks]`, show and hide take a zero-allocation fast path.
  Traps and fuel exhaustion are logged and never prevent the panel from opening or closing.
- **Privacy and sandbox:** Lifecycle hooks are not user gestures and never receive the search query,
  selected text, clipboard contents, or secrets. Even if declared in `[capabilities]`, `http`,
  `secrets`, `notify`, `clipboard`, `selection`, and `open` are withheld during hook turns (only
  `store`, `sensitive`, and the memory budget carry over), and `Shell.close()` is ignored. Secrets
  are never loaded or synced into hook instances, and outbound HTTP requests, secret reads/writes,
  and notifications are denied. Hooks stay strictly inside the WASM sandbox (no shell execution and
  no OS input-source APIs).

### Detail panes and metadata

`detail` on a list item, and the body of `plugin.detail`, are Markdown: headings, bold, italic, inline
and fenced code, lists, quotes, rules, `[label](url)` and bare links. Put facts in `metadata` instead of
a bullet list. Rows appear under the body in a split pane, or beside it in a full `Detail` view.

```blood
plugin.item(story.id, story.title,
    subtitle: "example.com",
    accessory: "744",
    accessory_icon: "bubble.left",
    metadata: [
        plugin.meta("Author", story.author, icon: "person.crop.circle.fill"),
        plugin.meta_link("Discussion", "", story.url),   // empty text shows the URL without its scheme
        plugin.meta_sep(),
        plugin.meta_tags("Topics", ["wasm", "macos"]),
    ])
```

- The pane already shows the item's title, so skip a leading `# title` (a repeated one is dropped).
- Links are clickable only for `http://` and `https://` URLs whose scheme `open` lists. Others read as text.
- The host keeps 32 rows and 12 tags per row, and shortens long titles, values and tags.
- Rebuild a plugin to use the new rows. Plugins built earlier keep working as they are.

### Images and copying image files

`plugin.item` (`ListItem`) and `plugin.grid_item` (`GridItem`) accept an optional `image:` URL
(CBOR key `im`). Switchblade fetches and decodes images on the host for visible rows and tiles only,
falling back to `icon` while loading, on error, or in `--demo`.

To copy or paste an image file from a URL, call `plugin.Clipboard.copy_image(url)` or
`plugin.Clipboard.paste_image(url)` (or set `Clip.image_url`, CBOR key `im`). Both require
`clipboard = "write"` (or `"read_write"`) and a direct user gesture. GIFs are validated and copied
or pasted as `.gif` files so animation is preserved; PNG, JPEG, and WebP images are transcoded to
PNG off the UI thread (on Linux, the host transcoder currently accepts PNG and GIF).

- **URL policy:** Only public `https://` URLs (up to 2,048 bytes) whose host matches `[capabilities].http`
  are allowed. Plaintext `http://`, `file://`, `data:`, userinfo, IP literals, `localhost`, and
  local/intranet suffixes are rejected, and redirects are not followed.
- **Limits:** Up to 4 concurrent preview fetches, 4 MiB max per preview (scaled to 512 px), 8 MiB
  max per copied/pasted image (scaled to 2,048 px; GIF headers up to 4,096 px), and a per-plugin-keyed
  `0600` LRU disk cache capped at 64 MiB and 512 files.
- **SVG:** On macOS, previews also accept SVG up to 1 MiB (`image/svg+xml`). Switchblade draws it whole, in the
  center of its row icon or grid tile, in a separate process that it stops after 3 seconds. Filters
  inside clipped or masked groups can draw in part or at low resolution. A file with `<!ENTITY` or an
  undeclared namespace prefix shows `icon`, as do all SVGs on Linux and Windows. `copy_image` and
  `paste_image` do not accept SVG.
- **Previews:** Plugin list rows and grid tiles currently show still previews; animated GIF playback
  inside plugin grids is not yet enabled.

## Sandbox & ABI (`plugin_abi = 1`)

- **Isolation:** bounded linear memory (16–64 MiB), separate per-event and per-view fuel budgets,
  call-depth and table caps, runtime-enforced `[capabilities]`, single SSRF-safe URL policy (no
  redirects followed automatically, no userinfo/CRLF/non-ASCII), sanitized UI strings (C0/C1, bidi
  overrides, and zero-width spoof characters stripped), and linear memory zeroed on trap or close.
- **Pure views:** `plugin_host_call` is rejected at runtime during `start`, `__wasm_call_ctors`, and
  `plugin_view`.
- **Zero-reentrancy Wasm ABI** (CBOR payloads in `libs/plugin/`, hosted by `libs/plugin-host/`):
  - Imports (`env`): `plugin_input_read(ptr, len) -> i32`, `plugin_output_write(ptr, len)`,
    `plugin_host_call(op, ptr, len) -> i32`, `plugin_host_reply(ptr, len) -> i32`.
  - Exports: `memory`, `plugin_abi_version() -> i32`, `plugin_init(input_len) -> i64`,
    `plugin_update(handle, input_len) -> i32`, `plugin_view(handle, slot_id) -> i32`.
- **Tier 1 views:** `List` (with optional split detail pane and host-side or plugin-side filtering),
  `Grid`, `Detail` (with metadata, vertical scrolling, and `pin_bottom`), and `Form` (`Text`,
  masked `Secret`, `TextArea`, `Checkbox`, `Dropdown`, with vertical scrolling that keeps the
  focused field in view). Actions with `confirm` text or `destructive = true` display an inline
  confirmation prompt (`↵` to confirm, `⎋` to cancel) before firing.

## Current limits

- Custom `Decl` UI views, host-brokered OAuth, file/folder handles, alarms, and `ClipWrite`
  auto-clear TTL are planned follow-ups.
- Plugin secrets are stored in atomic `0600` files inside Switchblade's data directory
  (not yet the OS keychain).
- `libs/bwasm` executes on the launcher's main loop bounded by fuel; moving execution to a dedicated
  background worker thread and fuzzing `libs/bwasm` are planned before loading untrusted third-party
  plugins.
