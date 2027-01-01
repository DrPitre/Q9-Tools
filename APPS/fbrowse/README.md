# Files

`fbrowse` is a graphical file browser and launcher for native Q9 WINMAN.
From the HDMI shell or a serial shell on a system with WINMAN, run:

```sh
fbrowse /dd <>>>/w &
```

The shell redirects all three standard paths to the next free WINMAN pane.
Omit `/dd` to start in the current data directory, or supply another volume
or folder. Build and install matching Q9-OS and Q9-Tools branches to include
`fbrowse` in the Pi 400 command set.

- Click a row to select it, then click **Open** for a folder or **Run** for
  a file. Double-click a row to open or run it directly. Use the mouse wheel
  or **Prev** and **Next** for longer lists.
- Use **Up** to go to the parent, **Volumes** to pick a device, and **Refresh**
  to reread the current location. The volume list includes `/dd` and
  enumerated filesystem devices. **Home** goes to `/dd`, **Apps** opens
  `/dd/CMDS`, and **Dots** shows dot-prefixed files.
- Use Up and Down to select, Enter or Right to open or run, and Left or
  Backspace to go up. **A** opens Apps, **D** goes Home, **V** opens Volumes,
  **R** refreshes, **H** toggles
  hidden files, **+** and **-** page, and **Q** closes the browser.
- Select a Q9 program file, such as `/dd/CMDS/mdir`, and choose **Run**.
  The browser runs the selected file directly with the current folder as the
  data directory. It supplies no arguments. The program takes over the
  browser pane until it exits. Press Enter to return to the file list.
- Use Alt-Tab to cycle between the pane and your shell. On the Pi 400,
  Alt-F1 focuses the primary shell. Drag the pane by its title in WINMAN's
  custom layout. Alt-S cascades the open panes.


## File actions

Click **Actions** for Copy, Move, Paste, Rename, Delete, and New folder.
The matching keys are **C**, **M**, **P**, **E**, **X**, and **N**.

- **Copy** or **Move** selects a file. Browse to the destination, choose
  **Paste**, and confirm its name. Existing entries are protected from
  overwrite. Move removes the original after a successful readback.
- **Rename** edits the selected name in its current folder. Directory
  renames follow the filesystem's rules. **Ctrl+U** clears the name field.
- **Delete** asks for confirmation. It can remove files and empty
  folders. **New folder** creates a folder in the current location.

Copy and Move apply to individual files.
