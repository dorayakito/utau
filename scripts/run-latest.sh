#!/usr/bin/env bash
# Rebuilds UTAU-RT incrementally (no-op if nothing changed) and launches the fresh build.
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$REPO/build"
LOG="${XDG_CACHE_HOME:-$HOME/.cache}/utau-rt-build.log"
mkdir -p "$(dirname "$LOG")"
: >"$LOG"

notify() { command -v notify-send >/dev/null && notify-send -a "UTAU-RT" -i "$REPO/data/utau-rt.svg" "$@"; }

if [[ ! -f "$BUILD/build.ninja" && ! -f "$BUILD/Makefile" ]]; then
    cmake -S "$REPO" -B "$BUILD" -G Ninja >>"$LOG" 2>&1
fi

# Only notify when there is real work (keeps the common no-change launch silent)
if ! ninja -C "$BUILD" -n 2>/dev/null | grep -q 'no work to do'; then
    notify "Compilando UTAU-RT…" "Aplicando as últimas edições antes de abrir."
fi

if ! cmake --build "$BUILD" >>"$LOG" 2>&1; then
    msg="A compilação falhou. Log: $LOG"
    if [[ -x "$BUILD/utau-rt" ]] && command -v kdialog >/dev/null; then
        kdialog --title "UTAU-RT" --warningyesno "$msg\n\nAbrir a build anterior mesmo assim?" || exit 1
    else
        notify -u critical "UTAU-RT: falha na compilação" "$msg"
        [[ -x "$BUILD/utau-rt" ]] || exit 1
    fi
fi

cd "$REPO" && exec "$BUILD/utau-rt" "$@"
