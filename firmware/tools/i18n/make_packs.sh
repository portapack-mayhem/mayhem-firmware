#!/usr/bin/env bash
# Rebuild sdcard/I18N/*.ppl from po/*.po. Downloads the pinned fonts into a
# cache directory on first run: Fusion Pixel (OFL 1.1) for kana/kanji/Hangul
# and as a fallback for Latin letters the firmware font can't compose.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="$HERE/../../../sdcard/I18N"
CACHE="${I18N_FONT_CACHE:-$HERE/.fonts}"
FUSION_VER="2026.09.25"
FUSION_URL="https://github.com/TakWolf/fusion-pixel-font/releases/download/$FUSION_VER"

fetch() {  # url file
  [[ -f "$2" ]] || curl -fsSL --retry 5 --retry-all-errors -o "$2" "$1"
}

mkdir -p "$CACHE" "$OUT"
for px in 12 8; do
  zip="$CACHE/fusion-pixel-${px}px-$FUSION_VER.zip"
  fetch "$FUSION_URL/fusion-pixel-font-${px}px-monospaced-bdf-v$FUSION_VER.zip" "$zip"
  unzip -o -q "$zip" '*.bdf' OFL.txt -d "$CACHE"
done
cp "$CACHE/OFL.txt" "$OUT/OFL.txt"

# po file | Fusion Pixel variant | display name (Latin-1)
build() {
  python3 "$HERE/build_lang_pack.py" --po "$HERE/po/$1.po" \
    --big "$CACHE/fusion-pixel-12px-monospaced-$2.bdf" \
    --small "$CACHE/fusion-pixel-8px-monospaced-$2.bdf" \
    --name "$3" --out "$OUT/$1.ppl"
}
build fr latin "French (Français)"
build de latin "German (Deutsch)"
build hu latin "Hungarian (Magyar)"
build vi latin "Vietnamese"
build ja ja "Japanese"
build ko ko "Korean"
