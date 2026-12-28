#!/bin/bash
# build_testapps.sh - produce real Windows 3.1 binaries for MacWin3 testing.
#
#   tools/build_testapps.sh <source-tree> [stage ...]
#
# <source-tree> is the folder that contains WIN31/, SONIC/ and WINHELP/.  It is
# only ever read: everything is copied to local/build first and the period
# toolchain that ships in the tree runs there, inside a headless DOSBox.
# Results land in local/apps/<APP>/.  Both folders are git-ignored, and nothing
# in them may be shipped.
#
# Without stage names every stage runs in order.  "list" prints the stages.
# DOS output of each stage: local/build/logs/<STAGE>.TXT

set -u
set -o pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
LOCAL=${MACWIN3_LOCAL:-$HERE/local}
BUILD=$LOCAL/build
APPS=$LOCAL/apps
W=$BUILD/win31
LOGS=$BUILD/logs
DOSBOX=${DOSBOX:-dosbox}
DOS_TIMEOUT=${DOS_TIMEOUT:-900}

die()  { echo "error: $*" >&2; exit 1; }
note() { printf '%-10s %s\n' "$1" "$2"; }

# dos NAME DIR  <<batch lines>>
#   Runs the batch lines read from stdin with DIR as the current directory of
#   the build drive.  Standard output goes to logs/NAME.TXT.
dos() {
    local name=$1 dir=$2 log
    log=$LOGS/$name.TXT
    mkdir -p "$BUILD/tmp/$name" "$BUILD/run" "$LOGS"
    rm -f "$log"
    {
        printf '@echo off\r\n'
        printf 'path=d:\\hostbin;d:\\win31\\dev\\tools;z:\\\r\n'
        printf 'set lib=d:\\win31\\core\\libw;d:\\win31\\dev\\lib;d:\\sonic\\tools\\lib\r\n'
        printf 'set include=d:\\win31\\core\\inc;d:\\win31\\dev\\inc\r\n'
        printf 'set tmp=d:\\tmp\\%s\r\nset temp=d:\\tmp\\%s\r\n' "$name" "$name"
        printf 'set make=xmsmake\r\n'
        printf 'cd %s\r\n' "$(printf %s "$dir" | tr / '\\')"
        # DOSBox does not pass a redirection of "call" on to the batch file, so
        # every command that produces output gets its own.
        awk -v lf="d:\\\\logs\\\\$name.txt" '
            /^(cd|set|if|rem|goto|path)[ .=\\]|^:|^d:$/ { printf "%s\r\n", $0; next }
            NF { printf "%s >> %s\r\n", $0, lf }'
    } > "$BUILD/run/$name.BAT"
    cat > "$BUILD/dosbox.conf" <<'CONF'
[sdl]
output=texture
[dosbox]
memsize=32
[cpu]
core=auto
cputype=auto
cpu_cycles=max
cpu_cycles_protected=max
[dos]
ver=6.22
xms=true
ems=true
umb=true
[autoexec]
CONF
    SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$DOS_TIMEOUT" "$DOSBOX" --noprimaryconf --nolocalconf \
        -conf "$BUILD/dosbox.conf" -c "mount d \"$BUILD\"" -c "d:" \
        -c "call run\\$name.bat" -c "exit" \
        > "$LOGS/$name.host.log" 2>&1
    local rc=$?
    [ $rc -eq 124 ] && note "$name" "DOSBox timed out after ${DOS_TIMEOUT}s"
    return $rc
}

# in-tree path helper: case-insensitive on the default macOS filesystem.
pub_lib() { cp -f "$W/$1" "$W/DEV/LIB/"; }
pub_inc() { local f; for f in "$@"; do cp -f "$W/$f" "$W/DEV/INC/"; done; }

stage_copy() {
    local d
    mkdir -p "$W/DRIVERS" "$BUILD/sonic" "$LOGS" "$BUILD/tmp"
    for d in APPS CORE DEV SDK BUILD HELP; do cp -Rcp "$TREE/WIN31/$d" "$W/"; done
    cp -Rcp "$TREE/WIN31/DRIVERS/SOUND" "$TREE/WIN31/DRIVERS/KEYBOARD" "$W/DRIVERS/"
    cp -Rcp "$TREE/SONIC/TOOLS" "$BUILD/sonic/"
    chmod -R u+rwX "$BUILD"
    pub_inc SDK/COMMDLG/{COMMDLG,DLGS,CDERR}.H SDK/OLE/CLIENT/OLE.H \
            CORE/SHELL/LSTRFNS.H
    # The TOOLHELP sources are not in the tree; its header is, with SONIC.
    cp -f "$BUILD"/sonic/TOOLS/INC/TOOLHELP.{H,INC} "$W/DEV/INC/"
}

stage_libw() {
    dos LIBW win31/core/inc <<'B'
xmsmake /x -
cd ..\libw
xmsmake /x -
cd clib
xmsmake /x -
B
    cp -f "$W"/CORE/LIBW/CLIB/*.LIB "$W/DEV/LIB/"
    cp -f "$W"/CORE/LIBW/LIBENTRY.OBJ "$W/DEV/LIB/"
}

# nm NAME DIR [nmake arguments]: one makefile in one directory.
nm() {
    local name=$1 dir=$2
    shift 2
    # XMSMAKE is the NMAKE that swaps itself out to extended memory; with the
    # plain one the compiler runs out of heap on the larger sources.
    echo "xmsmake /x - $*" | dos "$name" "win31/$dir"
}

stage_lz() {
    nm LZLIBS CORE/LZ/LIBS
    nm LZDLL  CORE/LZ/LZEXPAND
}

stage_ole() {
    nm OLECLI SDK/OLE/CLIENT RETAIL=1
    nm OLESVR SDK/OLE/SERVER RETAIL=1
    pub_lib SDK/OLE/CLIENT/RETAIL/OLECLI.LIB
    pub_lib SDK/OLE/SERVER/RETAIL/OLESVR.LIB
}

stage_ddeml() { nm DDEML SDK/DDEML; pub_lib SDK/DDEML/DDEML.LIB; }

stage_commdlg() { nm COMMDLG SDK/COMMDLG; pub_lib SDK/COMMDLG/COMMDLG.LIB; }

stage_ver() { nm VER SDK/VER; pub_lib SDK/VER/VER.LIB; }

stage_shell() { nm SHELL CORE/SHELL/LIBRARY; pub_lib CORE/SHELL/LIBRARY/SHELL.LIB; }

stage_apps() {
    nm COMMON   APPS/COMMON
    nm NOTEPAD  APPS/NOTEPAD
    nm WINMINE  APPS/GAMES/WINMINE
    nm SOL      APPS/GAMES/SOL
    nm CALC     APPS/CALC
    nm CLOCK    APPS/CLOCK
    nm CHARMAP  APPS/CHARMAP
    nm CARDFILE APPS/CARDFILE
    nm CALENDAR APPS/CALENDAR
    nm WRITE    APPS/WRITE
    nm PBRUSH   APPS/PBRUSH
    nm TERMINAL APPS/TERMINAL /f terminal.mak
    nm CLIPBRD  APPS/CLIPBRD
    nm SYSEDIT  APPS/SYSEDIT
    nm PACKAGER APPS/PACKAGER
    nm RECORDER APPS/RECORDER
}

stage_shellapps() {
    nm PROGMAN  CORE/SHELL/PROGMAN
    nm WINFILE  CORE/SHELL/WINFILE
    nm TASKMAN  CORE/SHELL/TASKMAN
    # The makefile adds the resources in a second step that NMAKE skips when
    # both steps fall into the same two-second DOS time stamp.  Do it here.
    printf '%s\n' 'xmsmake /x -' 'rc -31 control.res main.cpl' |
        dos CONTROL win31/CORE/SHELL/CONTROL
    nm PRINTMAN CORE/SHELL/PRINTMAN
    nm CPL      CORE/SHELL/CPL
}

stage_extras() {
    nm SSCOMMON CORE/SHELL/SCRNSAVE/COMMON
    nm SCRNSAVE CORE/SHELL/SCRNSAVE/DEFAULT
    nm SSFLYWIN CORE/SHELL/SCRNSAVE/FLYWIN
    nm SSMARQUE CORE/SHELL/SCRNSAVE/MARQUEE
    nm SSMYST   CORE/SHELL/SCRNSAVE/MYSTIFY
    nm SSSTARS  CORE/SHELL/SCRNSAVE/STARS
    nm WINTUTOR APPS/TUTOR
    nm DRWATSON SDK/SHERLOCK
    nm WINVER   APPS/SETUP/WINVER
    nm FONTS    CORE/FONTS
}

stage_help() { nm HELP HELP /i; }

stage_winhelp() {
    local d
    cp -Rcp "$TREE/WINHELP" "$BUILD/winhelp.new"
    rm -rf "$BUILD/winhelp"
    mv "$BUILD/winhelp.new" "$BUILD/winhelp"
    chmod -R u+rwX "$BUILD/winhelp"
    # Real-mode tools, no browser database.
    printf '[nmake]\r\nBROWSE=0\r\n' > "$BUILD/winhelp/TOOLS.INI"
    # The parent makefile includes makefiles of parts that are not in the tree.
    for d in FORAGE HC SHED; do
        mkdir -p "$BUILD/winhelp/HELP3.1/SRC/$d"
        [ -f "$BUILD/winhelp/HELP3.1/SRC/$d/MAKEFILE" ] ||
            printf '# not in the source tree\r\n' \
                > "$BUILD/winhelp/HELP3.1/SRC/$d/MAKEFILE"
    done
    # The original build machine stamped this string.
    printf '#define szVerUser\t"local test build"\r\n' \
        >> "$BUILD/winhelp/HELP3.1/INC/VERNUM.H"
    dos WINHELP winhelp/help3.1 <<'B'
path=d:\winhelp\thctools\binr;d:\winhelp\thctools\bin;d:\win31\dev\tools;z:\
set lib=d:\winhelp\thctools\lib
set include=d:\winhelp\thctools\include
set INIT=d:\winhelp
set HELPDIR=d:\winhelp\help3.1
set CL=used
set MASM=used
d:\win31\dev\tools\xmsmake /x - DEBUG=0 BROWSE=0 HELPDIR=d:\winhelp\help3.1
B
}

# sonic NAME DIR: one multimedia component, retail flavour.
sonic() {
    dos "$1" "sonic/$2" <<'B'
path=d:\sonic\tools\bin;d:\win31\dev\tools;z:\
set lib=d:\sonic\lib;d:\sonic\tools\lib
set include=d:\sonic\inc;d:\sonic\tools\inc
set make=
set debug=NO
xmsmake /x - DEBUG=NO
B
}

stage_multimedia() {
    cp -Rcp "$TREE/SONIC/." "$BUILD/sonic/"
    chmod -R u+rwX "$BUILD/sonic"
    mkdir -p "$BUILD"/sonic/{BIN,LIB,INC}
    cp -f "$BUILD"/sonic/RINC/MMSYSVER.{H,VER} "$BUILD/sonic/INC/"
    sonic MMSYSTEM MMSYSTEM
    sonic MMSOUND  MMSOUND
    # Only the include file of the timer's virtual device is needed here.
    cp -f "$BUILD/sonic/TIMER/VTDAPI/VTDAPI.INC" "$BUILD/sonic/INC/"
    sonic TIMER    TIMER
    sonic MCIWAVE  MCIWAVE
    sonic MCISEQ   MCISEQ
    sonic MCICDA   MCICDA
    sonic DRIVERS  CPL/DRIVERS
    sonic MIDIMAP  CPL/MIDI
    sonic SND      CPL/SOUND
    sonic SOUNDREC SOUNDREC
    sonic MPLAYER  MPLAYER
}

# take APP file...: copy files into local/apps/APP; a missing one is reported.
take() {
    local app=$1 f
    shift
    mkdir -p "$APPS/$app"
    for f in "$@"; do
        if [ -f "$f" ]; then cp -f "$f" "$APPS/$app/"
        else note "$app" "missing: ${f#"$BUILD"/}"; fi
    done
    chmod u+w "$APPS/$app"/*
}

stage_collect() {
    local A=$W/APPS H=$W/HELP C=$W/CORE/SHELL S=$BUILD/sonic P=$TREE a
    take NOTEPAD  $A/NOTEPAD/NOTEPAD.EXE $H/NOTEPAD.HLP $A/README/README.TXT \
                  $A/README/WININI.TXT
    take WINMINE  $A/GAMES/WINMINE/WINMINE.EXE $H/WINMINE.HLP
    take SOL      $A/GAMES/SOL/SOL.EXE $H/SOL.HLP
    take CALC     $A/CALC/CALC.EXE $H/CALC.HLP
    take CLOCK    $A/CLOCK/CLOCK.EXE
    take CHARMAP  $A/CHARMAP/CHARMAP.EXE $H/CHARMAP.HLP
    take CARDFILE $A/CARDFILE/CARDFILE.EXE $H/CARDFILE.HLP
    take CALENDAR $A/CALENDAR/CALENDAR.EXE $H/CALENDAR.HLP
    take WRITE    $A/WRITE/WRITE.EXE $H/WRITE.HLP $A/README/{README,WININI}.WRI \
                  $A/README/{SYSINI,PRINTERS,NETWORKS}.WRI $A/WRITE/FILESPEC.WRI
    take PBRUSH   $A/PBRUSH/PBRUSH.EXE $A/PBRUSH/PBRUSH.DLL $H/PBRUSH.HLP \
                  $A/WALLPAPE/*.BMP
    take TERMINAL $A/TERMINAL/TERMINAL.EXE $H/TERMINAL.HLP
    take CLIPBRD  $A/CLIPBRD/CLIPBRD.EXE $H/CLIPBRD.HLP
    take SYSEDIT  $A/SYSEDIT/SYSEDIT.EXE
    take PACKAGER $A/PACKAGER/PACKAGER.EXE $H/PACKAGER.HLP
    take RECORDER $A/RECORDER/RECORDER.EXE $A/RECORDER/RECORDER.DLL \
                  $H/RECORDER.HLP
    take PROGMAN  $C/PROGMAN/PROGMAN.EXE $H/PROGMAN.HLP
    take WINFILE  $C/WINFILE/LFN/WINFILE.EXE $H/WINFILE.HLP
    take TASKMAN  $C/TASKMAN/TASKMAN.EXE
    take CONTROL  $C/CPL/CONTROL.EXE $C/CONTROL/MAIN.CPL \
                  "$S"/BIN/{SND,DRIVERS}.CPL $H/CONTROL.HLP
    take PRINTMAN $C/PRINTMAN/PRINTMAN.EXE $H/PRINTMAN.HLP
    take WINVER   $A/SETUP/WINVER/WINVER.EXE
    take WINTUTOR $A/TUTOR/WINTUTOR.EXE $A/TUTOR/WINTUTOR.DAT
    take DRWATSON $W/SDK/SHERLOCK/DRWATSON.EXE
    take WINHELP  "$BUILD"/winhelp/HELP3.1/NBIN/WINHELP.EXE \
                  $H/{WINHELP,GLOSSARY,APPS}.HLP
    take SCRNSAVE $C/SCRNSAVE/{DEFAULT/SCRNSAVE,FLYWIN/SSFLYWIN}.SCR \
                  $C/SCRNSAVE/{MARQUEE/SSMARQUE,MYSTIFY/SSMYST}.SCR \
                  $C/SCRNSAVE/STARS/SSSTARS.SCR
    take SOUNDREC "$S"/BIN/SOUNDREC.EXE $H/SOUNDREC.HLP "$S"/RESOURCE/*.WAV
    take MPLAYER  "$S"/BIN/MPLAYER.EXE $H/MPLAYER.HLP "$S"/RESOURCE/*.WAV \
                  "$S"/RESOURCE/*.MID

    # Libraries and drivers that belong to Windows itself.
    take SYSTEM $C/LIBRARY/SHELL.DLL $W/SDK/COMMDLG/COMMDLG.DLL \
         $W/SDK/DDEML/RETAIL/DDEML.DLL $W/SDK/OLE/CLIENT/RETAIL/OLECLI.DLL \
         $W/SDK/OLE/SERVER/RETAIL/OLESVR.DLL $W/SDK/VER/VER.DLL \
         $W/CORE/LZ/LZEXPAND/LZEXPAND.DLL \
         "$S"/BIN/{MMSYSTEM.DLL,MMTASK.TSK,MMSOUND.DRV,TIMER.DRV} \
         "$S"/BIN/{MCIWAVE,MCISEQ,MCICDA,MIDIMAP}.DRV "$S"/BIN/MIDIMAP.CFG \
         "$P"/WINHELP/THCTOOLS/SUITE/TOOLHELP.DLL
    take FONTS $(find $W/CORE/FONTS -iname '*.fon') \
         $W/CORE/FONTS/TRUETYPE/*.TTF "$P"/WIN31/DEV/WINDOWS/*.FOT

    # Binaries that are already in the tree.
    P=$TREE/WIN31
    take SOUNDREC_DEBUG "$TREE"/SONIC/31/DEV/WINDOWS/SOUNDREC.EXE
    take MPLAYER_DEBUG  "$TREE"/SONIC/31/DEV/WINDOWS/MPLAYER.EXE
    take DBWIN    "$P"/DEV/TOOLS/DBWIN.{EXE,DLL,TXT}
    take DBWIN_SONIC "$TREE"/SONIC/TOOLS/BIN/DBWIN.EXE
    take SHED     "$P"/DEV/TOOLS/SHED.{EXE,HLP}
    take WPS      "$P"/DEV/TOOLS/WPS.EXE
    take MAPSYM32 "$P"/DEV/TOOLS/MAPSYM32.EXE
    take MORICONS "$P"/DEV/WINDOWS/MORICONS.DLL
    take NWPOPUP  "$P"/DEV/WINDOWS/{NWPOPUP.EXE,NETWARE.DRV,NETWARE.HLP}
    take REFQHW   "$P"/APPS/TUTOR/DATABASE/REFQHW.EXE
    take BMPREFW  "$P"/APPS/TUTOR/DATABASE/{BMPREFW.EXE,MSTAGW.DLL}
    P=$TREE/WINHELP
    take WATT     "$P"/THCTOOLS/SUITE/{WATT*.DLL,WATTDRVR.EXE} \
         "$P"/THCTOOLS/SUITE/{TIMER,CWTRAP,TOOLHELP,COMMDLG}.DLL
    take HELPDEMO "$P"/HELP3.1/BIN/{TESTDLL.EXE,WPF.EXE,WPF.DLL,DDEWND.DLL} \
         "$P"/HELP3.1/BIN/{BITMAP,FTENGINE,FTUI,FX}.DLL \
         "$P"/THCTOOLS/SUITE/TF{1A,3,4,4A}.HLP
    P=$TREE/WIN31/DRIVERS/PRINTERS/ENTWOOD
    take SFINST   "$P"/WIN31/{SFINST,SF4019,CAN_ADF}.EXE
    take SFFLEX   "$P"/SFFLEX.EXE
}

# Compare what was built with the file sizes in the original setup's own list.
stage_verify() {
    python3 "$HERE/tools/nedump.py" --check "$APPS" > "$LOGS/CHECK.txt"
    grep -v '  ok$' "$LOGS/CHECK.txt"
    note verify "$(grep -c '  ok$' "$LOGS/CHECK.txt") valid Windows NE files"
    find "$APPS" -type f \( -name '*.EXE' -o -name '*.DLL' -o -name '*.CPL' \
        -o -name '*.SCR' -o -name '*.DRV' -o -name '*.TSK' -o -name '*.HLP' \
        -o -name '*.FON' \) -exec stat -f '%z %N' {} + | sort -k2 |
    awk -F, -v apps="$APPS/" '
        NR == FNR { sub(/\r$/, ""); if ($10 ~ /^[0-9]+$/) want[$1] = $10; next }
        { size = $0; sub(/ .*/, "", size); path = substr($0, length(size) + 2)
          sub(apps, "", path); n = split(path, part, "/"); f = part[n]
          if (!(f in want)) state = "not listed"
          else if (want[f] == size) state = "same size"
          else state = "listed as " want[f]
          printf "%-28s %7d  %s\n", path, size, state }
    ' "$TREE/WIN31/APPS/SETUP/LAYOUTS.DAT" - > "$LOGS/SIZES.txt"
    note verify "$(grep -c 'same size' "$LOGS/SIZES.txt") files have the exact size of the original release list"
}

stage_imports() {
    python3 "$HERE/tools/nedump.py" --imports-summary "$APPS" \
        --names "$W/CORE/LIBW/LIBW.LIB" --names "$W/DEV/LIB" \
        --names "$BUILD/sonic/TOOLS/LIB" -o "$APPS/IMPORTS.txt"
}

main() {
    local all="copy libw lz ole ddeml commdlg ver shell apps shellapps extras help winhelp multimedia collect verify imports" s
    [ $# -ge 1 ] || { sed -n '2,15p' "$0"; exit 2; }
    TREE=$(cd "$1" 2>/dev/null && pwd) || die "no such folder: $1"
    shift
    [ -d "$TREE/WIN31/APPS" ] || die "$TREE does not contain WIN31/APPS"
    case "$BUILD/" in "$TREE"/*) die "the build folder must not be inside the source tree";; esac
    if [ "${1:-}" = list ]; then echo "$all"; exit 0; fi
    mkdir -p "$BUILD" "$APPS"
    for s in ${*:-$all}; do
        note "$s" "running"
        "stage_$s" || note "$s" "FAILED (see $LOGS)"
    done
}

[ "${BASH_SOURCE[0]}" = "$0" ] && main "$@"
