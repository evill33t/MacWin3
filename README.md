# MacWin3

MacWin3 runs 16-bit Windows 3.1 programs on Apple silicon Macs and makes them look like Mac apps. Their menus are
in the menu bar, their windows have native title bars, and Save, Print and message boxes are the Mac's own.

It doesn't start Windows. Only the program's own x86 code is interpreted; the Windows system libraries it calls
(KERNEL, USER, GDI and others) are native code in MacWin3.

**You need your own Windows programs.** MacWin3 includes neither Windows nor any program for it.

![A dialog of a 16-bit Windows program with Mac buttons, lists and fields, in light and in dark mode](docs/images/controls.png)

<p align="center">
  <img src="docs/images/studio.png" width="41%" alt="Studio, a drawing program with its own tool bar">
  <img src="docs/images/plasma.png" width="26%" alt="Plasma, an animated colour demo with moving figures">
  <img src="docs/images/banner.png" width="29%" alt="Banner, a page with a star, line patterns and rotated text">
</p>

The pictures show 16-bit Windows programs written to test MacWin3; their source is in [tests/win16](tests/win16).

## What works

- Mac shortcuts: Ctrl+S is shown and used as Cmd+S, and Cmd+arrow keys move as in Mac programs
- Sharp text and controls on Retina displays, and dark mode
- The Mac's panels for files, printing, colours and fonts
- Long file names, documents dropped from the Finder, and copy and paste with Mac apps
- Sound, MIDI and recording
- Several programs at once, also with DDE and OLE between them
- Turning a Windows program into a Mac app with its own icon

It is tested with the programs that came with Windows 3.1, such as Write, Paintbrush, File Manager and Solitaire, and
with test programs written for this project. Other programs may need functions that are still missing:
`macwin3 --list-exports` shows the state of each one.

## Build

You need an Apple silicon Mac with macOS 14 or later, Xcode or its command line tools, CMake 3.25 or later, Ninja and
Python 3. MacWin3 uses no other libraries. So far it has only been run on macOS 27.

```sh
git clone https://github.com/evill33t/MacWin3.git
cd MacWin3
cmake -B build -G Ninja
ninja -C build macwin3
```

## Run a program

```sh
./build/macwin3 ~/Win/WRITE.EXE
```

Make a Mac app from it:

```sh
./build/macwin3 --make-app ~/Win/WRITE.EXE -o ~/Desktop
```

The app contains a copy of the Windows program, so pass it on only if that program's license allows it.

Drive C: is the folder `~/Library/Application Support/MacWin3/drive_c`; H: is your home folder. All options, drives and
Mac shortcuts are in [docs/USAGE.md](docs/USAGE.md).

## Limits

- No 32-bit Windows programs, DOS programs or Windows device drivers
- No Intel Macs
- Behaviour has not been compared side by side with a real Windows 3.1
- Some black lines and program icons are hard to see in dark mode
- Keep copies of important documents

## Tests

```sh
ninja -C build macwin3 tests
ctest --test-dir build
```

These run without any Windows programs. The other tests start real ones and expect them in `local/apps`, which is not
part of this repository; see [docs/USAGE.md](docs/USAGE.md#tests-of-the-project).

## Contributing

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains how MacWin3 is built. Please read its provenance rule first: no
code, texts or artwork from Windows may be added.

## License

[MIT](LICENSE). It covers MacWin3 only, not the Windows programs you run with it.

MacWin3 is not affiliated with Microsoft. Windows is a trademark of Microsoft Corporation.
