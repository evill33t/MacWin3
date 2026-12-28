# Using MacWin3

MacWin3 runs 16-bit Windows 3.1 programs (NE executables) on Apple silicon Macs. Each program appears as a Mac
app: its menus are in the menu bar, its windows have native title bars, and its message boxes and file dialogs
are the Mac's own.

## Running a program

    macwin3 [options] PROGRAM.EXE [arguments]

`PROGRAM.EXE` is a Mac path, or a DOS path such as `C:\WINDOWS\NOTEPAD.EXE`. Everything after it goes to the
program. Arguments that name existing Mac files are handed over as DOS paths, so this works:

    macwin3 ~/Win/NOTEPAD.EXE "~/Documents/My letter.txt"

The exit code is the program's own; 1 means it could not be started, 64 a mistake on the command line.

| Option | Meaning |
| --- | --- |
| `--container DIR` | Folder used as drive C:. Default `~/Library/Application Support/MacWin3/drive_c` |
| `--drive X=DIR` | Makes another Mac folder available as drive X: |
| `--scale 1` or `2` | Pixels per point. Default: what the display has. `1` gives the blocky original look |
| `--dark` | Dark controls and system colours |
| `--name NAME` | Name in the menu bar and the Dock |
| `--log CHANNELS` | Log channels, comma separated, or `all` (same as the variable `MACWIN3_LOG`) |
| `--list-exports` | Prints the built-in Windows API with its state (`ok`, `stub`, `value`) |
| `--verbose` | More messages |
| `--version` | Prints the version of MacWin3 |

### Sound

| Variable | Meaning |
| --- | --- |
| `MACWIN3_NOSOUND=1` | Opens no audio or MIDI device. Timing stays real, so programs do not notice |
| `MACWIN3_SOUNDFILE=FILE.wav` | Also writes everything that would be heard to a sound file |
| `MACWIN3_CD=DIR` | Uses the sound files of a folder, in the order of their names, as the tracks of an audio CD |

### Drives

| Drive | Folder |
| --- | --- |
| C: | The container, with `WINDOWS`, `WINDOWS\SYSTEM`, WIN.INI and SYSTEM.INI |
| D: | The folder of the program; also its current directory at the start |
| H: | Your home folder |
| Z: | The whole Mac file system |

Deeper folders get further letters when a program needs a short path. Long names appear under an 8.3 alias
(`MYLETT~1.TXT`); window titles and messages show the real name. Letters and aliases stay the same from one session
to the next and in all MacWin3 apps, because programs store such paths. The aliases are in the hidden file
`.macwin3-names` of the container; nothing is written into your own folders.

A document that a program moves or copies to another folder under its short name keeps its long one there.

A document keeps its permissions, tags, comments and creation date when a program saves it. If it is a symbolic link,
the file it leads to is saved. Links to folders appear in the lists of file dialogs, but not in File Manager, which
would otherwise delete or move what is behind them together with a folder. If a program has a document open for itself
alone, other MacWin3 apps cannot open it, as in Windows with SHARE.EXE.

## Making a Mac app

    tools/make_app.sh PROGRAM.EXE [-o DIR] [--name NAME] [--doc-types txt,wri] [--program-only] [--replace]
    tools/make_app.sh --all FOLDER [-o DIR]

or directly `macwin3 --make-app PROGRAM.EXE ...`. The result is a self-contained, ad-hoc signed app with

* the runtime and the program's folder. If the folder is a general one (Downloads, Desktop, the home folder or
  anything over 700 MB), only the program, files with its name and its libraries are copied. `--program-only`
  forces that. Links are replaced by what they lead to; a link to the program stands for the program in its own
  folder. Mac apps and hidden files stay behind, and a message names everything else that cannot be copied,
* an icon in all sizes made from the program's own icon,
* name and version from the program's version resource or module description; the build number (`CFBundleVersion`)
  is the version of MacWin3,
* document types: those of well-known programs, the `[Extensions]` of the container's WIN.INI, and `--doc-types`.

A warning names libraries that are neither built in nor in the app nor in the Windows folder of drive C:.

On its first start the app copies the program to
`~/Library/Application Support/MacWin3/Programs/<bundle identifier>`, where the program can write its files;
the signed app itself never changes. The identifier consists of the name and a number made from the name and the
place of the program, so that two programs never share a folder. Delete that folder to start afresh. All apps share
one drive C:. With `--container DIR` the folder `Programs` is beside DIR instead.

What the program or you change or delete in that folder stays that way. When the app is made again from a newer
program, the next start brings the new files and those that nobody has changed. `.macwin3.plist` in the folder
records what has arrived. A deleted program file (.EXE) comes back, because nothing could start without it.

Documents opened from the Finder reach the program on its command line. While it is running it gets them as
dropped files if it opens those, otherwise a second instance starts, like in the File Manager. (Write and Cardfile
insert dropped files into the open document as objects, so they start a second instance.)

An existing app is replaced only if `--make-app` created it from the same program and nobody has changed it since. It
keeps its identifier and with it its data. The same program means the same file name and module name in the same
folder, or in another one that holds all files of the app unchanged, since many different programs are called
SETUP.EXE. For a newer version in another folder say `--replace`. If another app has the name, the file name is added,
as in `Notepad (NOTEOLD).app`; with `--name` that is an error. To give an app a new runtime when the program's own
folder is gone, use the program inside it, for example
`tools/make_app.sh Notepad.app/Contents/Resources/Program/NOTEPAD.EXE`. The app keeps its name, too.

The old app stays complete until the new one is finished and checked, also when something fails or the command is
stopped. After a power failure or a forced end there may be a hidden folder `.macwin3-NUMBER` beside the app; the
next `--make-app` with the same output folder removes it. (On volumes that cannot swap two folders in one step,
such as some network volumes, the old app can be in there; that command puts it back.) The output folder has to be
on a disk with a Mac format: apps on FAT and exFAT cannot be signed.

Exit code: 0 when the app was made, 1 when that failed, 2 when the file is no 16-bit Windows program (DOS and 32-bit
programs, libraries), 64 for a mistake on the command line, 128 and more when it was stopped. `--all` skips the files
with code 2 and returns 1 if one of the others failed.

Apps made by earlier versions could share an identifier. When such an app is made again it gets its own, and its
first start copies the data from the old folder, which stays.

The signature is ad hoc: on another Mac the user has to allow the app once in System Settings, Privacy & Security.

## On the Mac

* Windows shortcuts appear as their Mac counterparts: Ctrl+S is shown and used as Cmd+S, Shift+Del as Cmd+X.
  Common commands without a shortcut (New, Open, Print, Undo, Select All ...) get the usual one.
* Cmd plus a key that no menu uses is delivered as Ctrl plus that key. Ctrl itself works too.
* Cmd+. is Ctrl+Break, which stops macros and long calculations; in dialogs it is Esc.
* Ctrl+click and two-finger click are the right mouse button.
* Cmd and Option with the cursor keys move as in Mac programs: Cmd+Left and Cmd+Right to the ends of the line,
  Cmd+Up and Cmd+Down to the ends of the text, Option+Left and Option+Right by words.
* Cmd+A selects the whole text in Write too, which has no command for it. For another editor without one, add
  `[compat]` and `MODULE=select-all-keys` to MACWIN3.INI in `WINDOWS`; MODULE is, as a rule, the name
  of its file without `.EXE`.
* A trackpad scrolls sideways too, where the window has a horizontal scroll bar.
* Windows that let the system choose their place come back where you left them. The places are in MACWIN3.INI in
  `WINDOWS`, section `[Window Positions]`.
* Programs started by another program, such as Program Manager, run beside it in the same Mac app. Option+Tab goes
  to the one used before, Option+Esc through all of them, and Ctrl+Esc opens the Task List if TASKMAN.EXE is in
  `WINDOWS`. The shortcut key of a Program Manager item brings its window to the front from anywhere.
* Cmd+Q asks the program to close, so it can offer to save. A program that has not reacted for five seconds can
  be ended by force.
* Settings (Cmd+,) has the appearance, standard resolution, and a button that shows drive C: in the Finder.

## Scripted tests

`--headless` runs a program on a virtual screen without touching the desktop. `--script FILE` (or `-` for
standard input) implies it.

    macwin3 --script test.txt --screenshot-dir out --container /tmp/c NOTEPAD.EXE

`--size WxH` sets the screen (1280x800), `--scale` its pixels per point (2). Exit code: the program's own, 2 when
a script command failed, 4 when the program crashed.

One command per line; `#` starts a comment, quotes keep spaces together. At the end of the script the program is
asked to quit. While a target window is set, coordinates count from the upper left corner of its contents;
`window @screen` switches to screen coordinates.

| Command | Effect |
| --- | --- |
| `wait MS` | Pauses |
| `idle [QUIET-MS [LIMIT-MS]]` | Waits until the program has nothing left to do (150, 10000) |
| `clock [YYYY-MM-DD] HH:MM[:SS]` | Sets the clock the program sees; it runs on from there. Random games deal the same way |
| `window TITLE` / `@active` / `@screen` | Chooses the target window by a part of its title |
| `click X Y [right\|middle\|double] [shift] [ctrl]` | Clicks |
| `move X Y`, `drag X1 Y1 X2 Y2 [right] [shift] [ctrl]` | Moves the pointer; drags, also a window by its title bar |
| `down [X Y] [right] [shift] [ctrl]`, `up [X Y] [right]` | Presses and releases a button in two steps; `up` also releases the keys |
| `wheel LINES [X Y]` | Scrolls; positive is up |
| `type TEXT` | Types characters |
| `key NAME [COUNT]` | Presses a key or combination: `enter`, `f5`, `ctrl+s`, `alt+f4` |
| `menu "File/Open..."` | Chooses a menu item. `\/` is a slash in a label, `#n` the n-th item |
| `popup "Item"` / `popup @cancel` | Chooses from an open context menu |
| `highlight "Item"` | The pointer comes to an item of the open context menu, which stays open |
| `answer VALUE` | Answers the next dialog: a button name, a file path, a colour, `cancel` |
| `emulate-dialogs on\|off` | `on` makes the program use the built-in Windows style dialogs instead of the queued answers |
| `screenshot PATH [window]` | Writes a PNG of the screen or only of the target window |
| `windows`, `menus`, `tree` | Print the windows, the menu bar, or all child windows |
| `close`, `zoom`, `minimize`, `restore`, `resize W H`, `moveto X Y` | What the title bar does |
| `drop PATH...` | Drops Mac files on the target window, at the pointer |
| `open PATH...` | Opens documents as the Finder does while the program runs |
| `clipboard [PNG]`, `set-clipboard TEXT`, `set-clipboard-image FILE` | Reads the clipboard, also its picture into a file, or sets it. It is separate from the Mac's |
| `pixel X Y [RRGGBB]` | Prints a pixel, or fails if it still differs after a second |
| `expect-window TITLE [MS]`, `expect-no-window TITLE [MS]` | Waits for a window, or for it to go away |
| `expect-log TEXT [MS]`, `expect-exit [MS]` | Waits for a new log line with TEXT, or for the program to end |
| `log TEXT`, `quit`, `kill` | Prints a line, asks the program to quit, stops at once |

Services answered without a user interface are logged as single lines, for example
`MSGBOX title|text|type`. Without a queued answer a message box gets its default button and a file dialog is
cancelled.

## Checking the Mac user interface

    macwin3 --mac-selftest DIR                 windows, layers, menus, input, alerts, icons
    macwin3 --mac-selftest DIR PROGRAM.EXE     starts, types, resizes and quits a real program
    macwin3 --mac-selftest DIR --script FILE PROGRAM.EXE     follows a script instead

All use the real AppKit code with transparent windows and never become the active app. The user's pointer,
clipboard and loudspeaker are left alone. They write PNG files to DIR and return 1 if a check failed. `--dark` and
`--scale 1` work here as well.

`tests/run_mac.py` plays the scripts in `tests/mac`; its head explains their first lines. The commands `wait`,
`idle`, `window`, `click`, `move`, `drag`, `down`, `up`, `type`, `menu`, `popup`, `answer`, `pixel`, `windows`,
`menus`, `clipboard`, `set-clipboard`, `resize`, `moveto`, `minimize`, `close`, `zoom`, `log`, `quit` and
`expect-exit` are like those above, except that keys and clicks are Mac events (`key cmd+s`, `key opt+left`,
`click X Y ctrl-click`). These are different or new:

| Command | Effect |
| --- | --- |
| `key SPEC [COUNT]` | With COUNT the key is held and repeats |
| `dead ACCENT LETTER` | An accent key and the letter it ends up on: `dead ´ é` |
| `wheel N [X Y] [points] [across]` | Notches, or points of a trackpad; `across` scrolls sideways |
| `drop X Y FILE...`, `open FILE...` | Files dropped on the window, or opened from the Finder |
| `live W H [STEPS [NAME]]` | Resizes with the mouse button down; tells how many steps showed a complete picture |
| `restore [key-first]` | Opens the minimised window; `key-first`: it gets the focus before it is open |
| `activate TITLE`, `app active\|inactive` | Changes to another window, or to another program and back |
| `shot [NAME]`, `layer [NAME]` | Writes a PNG of the window, or of its contents as the graphics hardware gets them |
| `stats-reset`, `stats [MAX]`, `startup [MS]` | Processor time, refreshes and memory; time to the first picture; fail above the limit |
| `expect-item PATH enabled\|disabled\|checked\|unchecked\|cmd-X` | Checks a menu item |
| `expect-title`, `expect-no-title`, `expect-key TITLE` | Waits for a window, for its end, or for its focus |
| `expect-memory MB` | The app uses less memory than that, as Activity Monitor counts it (waits up to 12 seconds) |
| `expect-menu-bar shown\|hidden` | The menu bar and the Dock make room for a window that covers the whole screen |
| `expect-windows N`, `expect-frame X Y W H` | Checks the number of windows, or place and size |
| `expect-alert TEXT`, `expect-clipboard TEXT` | Waits for a message or file panel, or for the clipboard |

## Tests of the project

    tests/run_all.sh [--build DIR] [--out DIR]     builds and runs everything below, takes about a minute
    ninja tests                                    builds the unit tests: processor, DOS, KERNEL, GDI, USER, SHELL
    ctest --test-dir build                         runs them and packaging_test.py; writes only into the build folder
    tests/smoke.py --bin build/macwin3             starts, draws and quits every program in local/apps
    tests/run_scripts.py --bin build/macwin3       plays the scenarios in tests/scripts; a word selects some of them
    tests/run_mac.py --bin build/macwin3           plays the scenarios in tests/mac in the real Mac user interface
    tests/packaging_test.py --bin build/macwin3    makes apps, also when things go wrong, and starts them
    tests/win16/build.sh                           compiles the Win16 test programs, needs tools/build_testapps.sh first

`tests/win16/conform` is a Windows program that checks documented Windows 3.1 behaviour from the inside. It writes
one line per check to `CONFORM.TXT` in its folder; words on its command line select groups of checks, for example
`macwin3 local/apps/CONFORM/CONFORM.EXE menus dialogs`. With the word `input` it writes down every input message it
gets instead. The head of `tests/run_scripts.py` explains what a scenario script may contain.
