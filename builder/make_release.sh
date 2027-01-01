#!/bin/bash
# make_release.sh <version> <kit> <folder with the three DLLs> <out dir>: the zip that players download
set -e
V=$1; KIT=$(realpath "$2"); DLL=$(realpath "$3"); OUT=$(realpath "$4"); R=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); D=$T/PSHome-Unbound; mkdir -p "$D"
"$R/launcher/build.sh" "$D/Unbound Launcher.exe"; cp -r "$KIT" "$D/kit"; cp "$DLL"/{amd_fidelityfx_vk,avcodec-61,avutil-59}.dll "$D/"
sed "s/@V@/$V/; s/\$/\r/" "$R/builder/README-player.txt" > "$D/README.txt"; sed 's/$/\r/' "$R/LICENSE" > "$D/LICENSE.txt"; cp "$R/THIRD_PARTY.md" "$R/recomplauncher.json" "$D/"; cp "$R/launcher/fonts/OFL-Montserrat.txt" "$D/kit/licenses/Montserrat.txt"
python3 -I "$R/builder/check_names.py" "$D"
Z="$OUT/PSHome-Unbound-$V-Windows-x64.zip"; rm -f "$Z"; (cd "$T" && zip -qr -9 "$Z" PSHome-Unbound); ls -la "$Z"; sha256sum "$Z"; rm -rf "$T"
