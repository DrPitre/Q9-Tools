# GShell

`gshell` is a graphical file manager and program launcher for native Q9 WINMAN.
From the HDMI shell or a serial shell on a system with WINMAN, run:

```sh
gshell /dd <>>>/w &
```

The shell redirects all three standard paths to the next free WINMAN pane.
Omit `/dd` to start in the current data directory, or supply another volume
or folder. Build and install matching Q9-OS and Q9-Tools branches to include
`gshell` in the Pi 400 command set. The older `fbrowse` command is a
compatibility entry point.

- Click an icon to select it, or double-click to open it. For longer folders,
  scroll, click the scrollbar track, or use **Prev** and **Next**. **View → Details** switches to a list.
- Click a drive on the left to open its root. The drive icons stay visible
  as you browse. The **Disk** menu also opens the parent folder, `/dd`, and
  `/dd/CMDS`.
- **Files** contains file operations and program launchers. **View** refreshes
  the current folder, toggles hidden files, and reloads file associations.
  Use **F**, **O**, or **J** for the Files, View, and Disk menus. Use the arrows
  and Enter to choose an item, or Escape to close the menu.
- Move between icons with the arrow keys and press Enter to open one.
  Backspace goes up. **A** opens Apps, **D** goes Home, **V** focuses the drives,
  **R** refreshes, **H** toggles
  hidden files, **+** and **-** page, and **Q** closes the browser.
- Select a Q9 program file, such as `/dd/CMDS/mdir`, and choose **Open**.
  Enter optional arguments and press Enter to launch it in a separate window.
  GShell stays open. When the program finishes, press Enter in its window to
  close it.
- **G** opens the **Run program** prompt for a command or absolute path.
  **S** opens a Q9 shell in the current folder.
- Use Alt-Tab to cycle between the pane and your shell. On the Pi 400,
  Alt-F1 focuses the primary shell. Drag the pane by its title in WINMAN's
  custom layout. Alt-S cascades the open panes.
- Resizing or maximizing the pane adds rows and columns of icons. The
  background fills the pane, and text and icons keep their size. The drive
  rail and current selection remain available while the folder view reflows.


## File actions

Use **Files** for Copy, Move, Paste, Rename, Delete, and New folder.
The matching keys are **C**, **M**, **P**, **E**, **X**, and **N**.

- **Copy** or **Move** selects a file. Browse to the destination, choose
  **Paste**, and confirm its name. Existing entries are protected from
  overwrite. Move removes the original after a successful readback.
- **Rename** edits the selected name in its current folder. Directory
  renames follow the filesystem's rules. **Ctrl+U** clears the name field.
- **Delete** asks for confirmation. It can remove files and empty
  folders. **New folder** creates a folder in the current location.

Copy and Move apply to individual files.

## File associations

GShell opens WAV files with `/dd/CMDS/play` by default. To add or override
associations, edit `/dd/SYS/gshell.cfg` and choose **View → Reload associations**.
Use one rule per line. Extensions are case-insensitive and omit the dot.

```text
# extension  program        argument mode
wav          /dd/CMDS/play  raw
txt          /dd/CMDS/list  quoted
log          /dd/CMDS/more  quoted
```

The handler receives the full path. Use `raw` for commands such as `play`
that take the entire parameter line, and `quoted` for commands that parse
arguments. Omitting the mode uses `raw`. Use `-` in place of a program to
disable a rule. The last rule for an extension takes precedence.
