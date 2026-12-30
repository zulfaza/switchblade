# Notes

Each note is one plain Markdown file, `<title>.md`. There is no database: other editors, Git and sync
tools can use the same folder. Switchblade shows the text as you typed it, with no Markdown styling.

## In the app (macOS)

| Command | What it does |
|---|---|
| Search Notes | Lists the notes. Each word you type must be in the title or the text. |
| New Note | Opens an empty note in the floating window. The file appears when the note has text. |
| Show or Hide Notes | Shows the last note above other windows, or hides it. |

No command has a default hotkey. To add one, select the command, press `⌘K` and choose Configure Hotkey.
In Search Notes: `↵` opens, `⌘E` renames, `⌘C` copies the text, `⌘↵` reveals the file, `⌘N` makes a note
and `⌘⌫` then `↵` moves the note to the Trash. Root also finds notes.

The window saves 0.8 seconds after an edit, and when you hide it, change notes or quit. If another program
changed the file in the meantime, both versions stay: yours goes to a second note, `<title> (conflict)`.
The same applies to a read-only note. When you select the window and typed nothing new, it shows the
newer text of the file. If the folder refuses a save, the text stays in the window and the title says why.
A quit waits 3 seconds for a slow folder. Then the text goes to `notes-unsaved.md` in the data folder, and
the next open of the window makes a note from it.

## Folder and limits

The default folder is `~/.local/share/switchblade/notes`. Change it in Settings › General › Notes Folder,
or with `switchblade ctl config set notes.folder <path>`. Switchblade does not move existing notes.
A folder that you choose must exist: Switchblade does not make it again when its disk is not connected.

- A note can hold 1 MB of text. The list and the search show the 2,000 newest notes, and a full folder
  refuses new notes.
- Search reads the text of the newest notes up to 8 MB in total. It finds the others by title.
- A save replaces the file, so Finder tags and the creation date do not stay.

## Command line

Every command prints JSON. It works when Switchblade runs and when it does not, on each platform.

```sh
switchblade ctl notes list [--limit N]
switchblade ctl notes search "trail map"
switchblade ctl notes read "Weekend trip"          # text, path and rev
switchblade ctl notes create "Weekend trip" "# Packing"
switchblade ctl notes append "Weekend trip" "- Tent"
switchblade ctl notes write "Weekend trip" "New text" --rev 993182170451573443
switchblade ctl notes rename "Weekend trip" "Summer trip"
switchblade ctl notes trash "Summer trip" --confirm   # macOS
```

- Give `write` the `rev` from `read`. Then a note that changed after the read is not replaced
  (`kept_both: true`). To replace a note that you did not read, use `--overwrite`: the old text first goes
  to a second note, `<title> (previous)`. `write` without one of them is an error.
- `append` and `write` change only a note that exists.
- An error that says that Switchblade did not answer can come after the change. Check the note first.
- Titles and text are private. A running app refuses `list`, `search` and `read` unless it started with
  `--allow-private`. Without it, `append` and `write` return no `rev`, and errors name no title or folder.
  When the app does not run, the command reads the files itself.
- One call can send about 64 KB and return about 256 KB. For a larger note, use the `path` in the error.

`switchblade mcp` has the same operations as `switchblade_notes_*` tools.
