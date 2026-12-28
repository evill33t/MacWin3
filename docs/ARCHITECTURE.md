# MacWin3 architecture

MacWin3 runs 16-bit Windows 3.x programs (NE executables) on Apple silicon Macs and presents them as
native Mac apps. It is a high-level emulator: only the program's own x86 code is interpreted. KERNEL,
USER, GDI and the other system DLLs are original native implementations.

    guest .EXE/.DLL code  ->  cpu interpreter  ->  host call trap  ->  native API (C++)
                                                                     |-> AppKit windows, menus, panels
                                                                     |-> CoreText / software raster surface

## Provenance rule
The Windows source tree the project owner has is reference material only. No code, comments, tables,
texts or artwork from it may be copied into this repository. Interface facts (ordinals, prototypes, structure
layouts, constants) are fine, and so are facts about behaviour that programs depend on where the SDK documentation
is silent or wrong; describe those in your own words. Corrections for faulty programs (`src/kernel/compat.cpp`)
recognise the place by a checksum, never by a copy of the program's bytes. Test programs live in `local/`, which is
git-ignored.

## Memory and CPU (`src/core`)
* One linear arena + an LDT. A guest pointer is selector:offset (`FarPtr`). `mem::ptr` checks bounds and throws
  `GuestFault`; an unhandled fault ends the task and shows a crash panel, never the whole process.
* Handles: movable global handles are `selector & ~1`, `GlobalLock` returns the selector. `__AHINCR` is 8.
* Every built-in API is reached through a `kHost` code segment whose entries hold opcode F1 + index.
  Handlers are typed C++ functions: `m.fn(57, "REGISTERCLASS", &RegisterClass)` derives the pascal argument
  layout from the signature. `src/spec/*.spec` lists every export; `api::finalize` turns missing ones into
  logging stubs that pop the right number of bytes and reports signature mismatches.
* `api::callFar` calls guest code (window procedures, callbacks) recursively on the task's stack.

## Tasks and threads
* Each Win16 task = one host thread, but only the holder of the single *baton* runs. All guest-visible
  state is therefore lock-free. `sched::wait` releases the baton; `sched::blocking` wraps short blocking host calls.
  What lasts until the user has done something (panels, message boxes, pop-up menus) goes through `sched::awaitHost`,
  which answers the messages of other programs meanwhile. Other programs would hang otherwise.
* Any call into program code may end in an exception: the program is ended (`TaskExit`), faults (`GuestFault`) or
  leaves with Throw (`api::GuestThrow`). State that is set for the time of such a call is reset by a destructor, and
  belongs to a window, a task (`thread_local`) or an object, not to a global variable with its old value on the stack:
  tasks do not nest. Destructors never send messages, wait or call program code themselves; clean-up that does so runs
  in the exit hooks, one `sched::cleanupStep` per window, device and so on.
* `tests/tasks_test.mm` covers programs that end at the wrong moment, and the scheduler under random load.
* The AppKit main thread never owns the baton. Host -> guest: `hostevents::post`. Guest -> host:
  `mainexec::run/post`. While the main thread waits for the guest (menu about to open), it keeps
  draining `mainexec`, so neither side can deadlock.
* A program started from Finder gets its own process (Dock icon, menu bar). Programs it starts with
  WinExec run as further tasks in the same process so DDE, shared handles and FindWindow keep working.

## Files (`src/kernel/vfs.cpp`, `dosfile.cpp`, `profile.cpp`)
Windows programs know a document by its 8.3 path, keep it for months, and save by deleting or renaming the old file.
The Finder, other apps and other MacWin3 processes change the same folders meanwhile. So:
* An alias belongs to one long name for the life of the process, whether the file exists or not. Whatever is handed
  out for a new file or used to reach one is also in `.macwin3-names` in the container, for the next session and for
  the other processes. The letters of deep folders are in MACWIN3.INI, `[AutoDrives]`.
* Whether two spellings are one file is for the volume to say (`lstat`), never for a comparison in Windows-1252, where
  all names of six Russian letters are the same.
* If the table gives an alias to one name and this process has counted it for another, the table wins as long as no
  program here has seen the alias. Once one has, it stays, and a path given out from then on gets a new alias.
* A program moves or copies a file to another folder by its alias, which belongs to another name there, perhaps of a
  document that is gone. The file keeps its own long name, and the alias is given to it (`carriedName`), unless the
  user has just chosen that name in a panel. If another app has a document under that alias there, the move fails.
* The alias base is unique in a folder, so `MYLETT~2.BAK` is the backup of `MYLETT~2.DOC`.
* `dosfile.cpp` remembers for 15 seconds what belonged to a name that became free (mode, access list, extended
  attributes, date of creation, symbolic link) and gives it to the new file.
* Remembering is a courtesy: on a full disk or in a read-only folder it is left out, and the save goes on.
* Files that processes share are changed under `vfs::FolderLock` and replaced in one step. DOS sharing modes are
  locks on bytes behind the end of what DOS can address.
* A search with wildcards leaves out symbolic links to folders; only lists for the user ask for them (`kLinks`).

## Windows (`src/user`)
* The complete window tree, message queues, controls and dialogs are emulated for exact Win16 semantics
  (subclassing, owner draw, WM_CTLCOLOR, EM_* and so on).
* Each top-level window is a real NSWindow with a software `Surface` for everything below the native title
  bar. Child windows, controls and MDI children are drawn into that surface.
* Guest screen coordinates are Mac points with the origin at the top left of the main screen.
  Native frames have no side borders: SM_CXFRAME = 0, SM_CYCAPTION = native title bar height, SM_CYMENU = 0
  because the menu lives in the menu bar.
* The menu of the active top-level window becomes the Mac menu bar. "Ctrl+X" accelerator labels are
  shown and work as Cmd+X; the original Ctrl keys keep working too.
* Overlapping top-level windows never invalidate each other; no WM_PAINT storms.
* TrackPopupMenu waits in `sched::awaitHost` with `servePopup` (menu.cpp), the message loop Windows runs at this point:
  paints, timers and posted messages reach the program while AppKit tracks the menu; keys and clicks belong to the menu.
  The main thread posts highlights, which become WM_MENUSELECT and WM_ENTERIDLE. EndMenu, WM_QUIT, the end of the window
  and the end of the program close the menu (`Platform::closeMenu`). So does another window that becomes active and, by
  way of WM_CANCELMODE, every dialog, message box and panel (`cancelModes`). WM_INITMENUPOPUP comes for all submenus beforehand.
* The menu is gone from the screen (`hostevents::popupClosed`) before the program is back from TrackPopupMenu, and a
  message it handles meanwhile may keep it for long. From then on input is for the program and other menus work again.
* A panel started while the main thread tracks a pop-up menu would run inside the event loop of that menu, which could not
  end before the panel. So the menu is cancelled and the panel comes afterwards (`MenuBar::withoutPopup`).

## Drawing (`src/gdi`)
* Software rasteriser on 0xFFRRGGBB surfaces. Surfaces and compatible bitmaps carry 2x pixels on Retina.
  Every primitive is computed on the 1x grid and replicated, so ROPs are exact; only text, theme parts and
  smooth images use the extra resolution.
* Controls are drawn with `gdi::drawPart`, which blits real AppKit control renderings (`platform/mac/theme`).
* Device is true colour (BITSPIXEL 24).
* Dark appearance: system colours are dark, but a program that sets no colours draws black on white. `inkFor` (raster.cpp)
  therefore looks at the background that text really lands on. On a dark *system* colour black becomes COLOR_WINDOWTEXT,
  other dark colours become lighter, and the white background nobody has set becomes that of the window. On anything the
  program painted itself black stays black, and COLOR_WINDOWTEXT becomes black where it is light. White that a program
  has asked for with SetBkColor stays white. In both appearances COLOR_GRAYTEXT is adjusted where it could not be told
  from the background, such as LTGRAY_BRUSH. Black pens are not changed.
* Fonts: System/Helv/MS Sans Serif map to the system font, scaled so classic dialog layouts still fit.

## Coding rules
* C++20, Objective-C++ with ARC, 4-space indent, no exceptions across the platform boundary, no third-party
  libraries. Warnings are errors in spirit. Comments explain why, not what.
* Guest strings are Windows-1252 bytes; UTF-8 only at the platform boundary (`text::toUtf8/fromUtf8`).
* Validate handles and pointers from the guest: bad handle -> documented failure value, like Windows 3.1.
* Never iterate a live container while sending messages; window procs may destroy anything. Re-look-up `Wnd*`
  by handle after every send.
