# Command line

`switchblade <command>` controls the running app. `switchblade ctl <command>` is the same, and
`switchblade mcp` gives the same operations to an agent as MCP tools. `switchblade ctl --help` lists
the commands. `switchblade <command> --help` explains one.

On macOS, turn on **Settings › General › Command Line Tool** to put `switchblade` on your `PATH`. It
links `/usr/local/bin/switchblade` to the app, and macOS asks for an administrator password. Turn it
off to remove the link.

## Rules

- **Result:** the exit code is `0` only when the command worked. `1` is a refusal or a failure, `2` is a
  wrong command line. Errors go to standard error.
- **JSON:** the commands from [Extensions](#extensions-and-plugins) to [Clipboard history](#clipboard-history) print short
  text, and one JSON line with `--json`: `{"ok":true,"data":...}` or `{"ok":false,"error":"..."}`. The
  other commands print JSON always.
- **Private data:** window titles, snippets, notes, menus, timer labels, the calculator history and live screenshots
  need an app that started with `--allow-private` or `--demo`. The clipboard history has its own switch.
- **State:** `run`, `actions run`, `open`, `menu press`, `windows <action>|run|layout apply` reply with `state`.
  `done`: it is done. `started`: it continues and the result comes later, so check it. `in_panel`: the
  panel asks you for the rest.
- **No answer:** when the app takes a request and does not answer, the command fails and says that the
  change may be done. Check before you try again.
- **Confirmation:** these need `--confirm`: `quicklinks remove`, `snippets remove`, `clipboard delete`,
  `notes trash`, `timers clear`, `windows close|quit`, `windows layout|size delete`, `menu press`, and each
  action or extension action that the lists mark with `confirm`. These work at once: `quit`, `ext remove`,
  `timers remove`, `hotkeys|aliases|favorites|hidden remove`, `emoji keywords --clear`, `config reset` and
  `opencode-password clear`.
- **App not running:** the command says so and exits with `1`. `status`, `search`, `commands`, `config`,
  `quicklinks`, `snippets list|add|set|remove`, `notes`, `import`, `ai-model`, `active-tab` and the `ext`
  pack commands also work without the app.
- **Socket:** put `--socket PATH` before the command to reach one instance: `switchblade ctl --socket PATH status`.

## The app

```sh
switchblade status                          # version, mode, visibility and counts
switchblade show                            # also: hide, quit
switchblade mode timers --reveal            # switch the view
switchblade toast "Build done" --reveal
switchblade pin toggle                      # keep the panel open when it loses focus
switchblade commands                        # view, command and Settings tab IDs
switchblade open "switchblade://mode/emoji"
switchblade active-tab                      # URL and title of the active browser tab
switchblade inspect --mode timers           # UI tree and layout audit
switchblade screenshot /tmp/switchblade.png
switchblade logs --limit 20
switchblade reload-shaders                  # for development; also: reload [path.dylib]
switchblade ctl '{"op":"status"}'           # one raw control request
```

## Search and actions

```sh
switchblade search "safari"                 # ranked results, does nothing else
switchblade run "cmd:window_left_half"      # a command, app or quicklink
switchblade run "Restart" --confirm         # one that asks first
switchblade actions list safari             # the ⌘K actions of the best result
switchblade actions list safari --row 2     # of result 2
switchblade actions run safari --action copy-path
switchblade actions run safari --action quit --confirm
switchblade actions run :3000 --action kill --key proc:4821:3000 --confirm
```

An action that continues in the panel needs `--reveal`. A missing argument is an error that names it.
`actions list` prints the key of the result. With `--key`, nothing runs when the result is another item now.
An action that needs `--confirm` also needs `--key`, unless the query is the exact name or key of the item. No
command approves or denies a permission request of OpenCode: only you do, in Switchblade.

## Extensions and plugins

```sh
switchblade ext list                        # packs and their commands
switchblade ext run uuid/generate           # run a command and print its result
switchblade ext run notes/search --query plan --limit 5
switchblade ext view 3 --offset 20          # read session 3 again
switchblade ext act 3 row-1 --action copy
switchblade ext submit 3 title=Plan --secret token < token.txt
switchblade ext back 3                      # also: close
switchblade ext refresh weather/now
switchblade ext status                      # schedule, last run and failure
switchblade ext menu-bar                    # what the menu bar items show, with the key of each row
switchblade ext menu-bar feeds/top --press 2 --row-key "command:open:42"
switchblade ext new my-pack                 # also: install, remove, validate, icons, logs
switchblade ext prefs weather list          # also: get, set, reset
```

A list or a form stays open as a session for five minutes. A secret goes through standard input, never
through an argument, and an empty secret is refused. A command that runs a program or AppleScript prints
private output, so it needs `--allow-private`. After the time limit such a program continues, and the error
says so. See [Extensions](EXTENSIONS.md) and [Plugins](PLUGINS.md).

## Settings, hotkeys and favorites

```sh
switchblade config list                     # every setting, its value and its allowed values
switchblade config get search.fallbacks
switchblade config set window_gaps 8
switchblade config reset window_gaps
switchblade ai-model get
switchblade hotkeys list                    # shortcuts of items, with conflicts
switchblade hotkeys set cmd:timers ctrl+opt+t
switchblade hotkeys set cmd:emoji ctrl+opt+t --replace
switchblade hotkeys set cmd:emoji cmd+s --force    # takes ⌘S from every app
switchblade hotkeys remove cmd:emoji
switchblade aliases set cmd:timers 'tm, tmr'  # replaces all its aliases; also: list, remove
switchblade favorites add cmd:timers --first
switchblade favorites list                  # also: remove
switchblade hidden add cmd:weather          # also: list, remove
```

An item is its key from `switchblade search`, or its exact title. The order of fallback searches, the app
folders and the ignored apps are `config` keys: `search.fallbacks`, `search.app_folders`,
`clipboard.ignored_apps` and `menu_search.ignored_apps`.

A privacy filter can only get stricter here. `config` adds entries to `clipboard.ignored_apps` and
`clipboard.ignored_patterns`, and turns on `clipboard.ignore_secrets`, `clipboard.encrypt` and
`screen_share_private`. Only Settings removes entries or turns them off, and `config reset --all` keeps them.

## Windows

```sh
switchblade windows list                    # number, app, title and state
switchblade windows focus notes             # words of the app and title
switchblade windows minimize 102            # or the number; also: unminimize
switchblade windows hide music              # the app of the window; also: show
switchblade windows close 102 --confirm
switchblade windows quit music --confirm
switchblade windows displays
switchblade windows commands                # what `windows run` takes
switchblade windows run left-half           # on the frontmost window
switchblade windows layout save "Two Up"
switchblade windows layout list
switchblade windows layout apply "Two Up"
switchblade windows layout rename "Two Up" --to Desk
switchblade windows layout delete Desk --confirm
switchblade windows size set "Tall Note" --width 480 --height 90% --position right
switchblade windows size list
switchblade windows size delete "Tall Note" --confirm
```

`hide`, `show` and layouts work only on macOS.

## Emoji

```sh
switchblade emoji search party --limit 3
switchblade emoji copy "waving hand"
switchblade emoji keywords rocket --set "launch day"
switchblade emoji keywords rocket --clear
switchblade emoji tone 👋 --set medium
```

`config set emoji_skin_tone medium` sets the tone of every emoji.

## Menus, audio and sleep

```sh
switchblade menu list save                  # menu items of the front app
switchblade menu press "File > Save" --app Preview --confirm   # or: --pid N from the list
switchblade audio list                      # devices, volume and mute
switchblade audio output "Mac Studio Speakers"
switchblade audio input "Shure MV7"
switchblade audio volume 40
switchblade audio mute                      # also: unmute
switchblade keep-awake on                   # also: off; without a word it prints the state
switchblade keep-awake for 2h               # also: until 5pm
```

## Calculator and timers

```sh
switchblade calc "15% of 240"
switchblade calc 3 miles in km
switchblade calc history
switchblade timers start 10m tea
switchblade timers list                     # number, time, kind, state and label
switchblade timers add 60                   # seconds
switchblade timers pause                    # also: resume, reset, remove
switchblade timers clear --confirm          # remove the timers that are done
```

With more than one timer, give the number that `timers list` prints. A stopwatch shows its elapsed time and
refuses `add`. An alarm or reminder refuses `reset`.

## Snippets

```sh
switchblade snippets list
switchblade snippets add ";hi" Greeting 'Hello {argument name="who"}'
switchblade snippets expand ";hi" --set who=Ada
switchblade snippets expand ";hi" --set who=Ada --paste
switchblade snippets set --pin ";hi"
switchblade snippets remove ";hi" --confirm
```

`expand` prints the text. `--copy` puts it on the clipboard and `--paste` pastes it into the front app. A
missing argument is an error that names it. `{selection}` is empty here. A snippet that reads the clipboard
needs the switch below, and only copies or pastes.

## Clipboard history

```sh
switchblade clipboard list --limit 5         # number, kind, app and preview
switchblade clipboard search invoice from:Mail today
switchblade clipboard get 12                 # the whole text
switchblade clipboard copy 12
switchblade clipboard paste 12 --plain
switchblade clipboard pin 12                 # also: unpin
switchblade clipboard delete 12 --confirm
```

These commands are off. Turn them on in Settings › Clipboard › Allow CLI to Read Clipboard. Only that switch
opens them: `--allow-private` does not, and `config set clipboard.cli_access` can only turn them off. A clip
that holds a key or a token, matches an ignored pattern, or comes from an ignored app or a password manager
never shows, also when you turned off the filter for new copies. The same switch guards each other way to
clipboard text: `search`, `inspect`, `screenshot`, the clip count in `status`, and snippets, scripts and
extensions that read the clipboard. The number of a clip is good until
Switchblade restarts.

## Notes

```sh
switchblade notes list --limit 20
switchblade notes search "trail map"
switchblade notes create "Weekend trip" "# Packing"
switchblade notes read "Weekend trip"        # text, path and rev
switchblade notes append "Weekend trip" "- Tent"
switchblade notes write "Weekend trip" "New text" --overwrite   # or: --rev R from `read`
switchblade notes rename "Weekend trip" "Summer trip"
switchblade notes trash "Summer trip" --confirm   # macOS
```

Each reply is JSON. See [Notes](NOTES.md) for the rules.

## Quicklinks and import

```sh
switchblade quicklinks list
switchblade quicklinks add shop "https://example.com/?q={query}" --name Shop
switchblade quicklinks remove shop --confirm
switchblade quicklinks save-tab --keyword now
switchblade import export.json --dry-run    # Raycast, Alfred, Espanso and other formats
```

## GIFs

```sh
switchblade gif ./clip.mp4 0:02-0:05 "Hello"
switchblade config set gif.provider klipy        # off (default), klipy or giphy
switchblade config set gif.klipy_key YOUR_KEY    # or gif.giphy_key
```

Online search is off until you set a provider and your own API key. Then Search GIFs sends the text that
you type there, and your key, to that provider only. `config` shows a key as `set` or `unset`, never its
value. The keys are in `gif.tsv` (mode 0600). `config reset --all` turns online search off and keeps the keys.
