#!/bin/bash
# ΔCam release: app package. Runs INSIDE the symbian build container, cwd = /w (build dir). Nothing is sent to a phone.
set -euo pipefail
. /src/env.sh
VER=0,9,2
TGT=DCam
UID3=0xE0DC0A01
qmake -spec /toolchain/sdk/mkspecs/symbian-gcce "ICON=DCam_icon.svg" dcam.pro -after "DEPLOYMENT.display_name=ΔCam"
rm -f $TGT.exe ${TGT}_unc.exe $TGT.mif $TGT.rsc
set +e
make -j2 > make.log 2>&1
MRC=$?
set -e
grep -E -i "error|warning|undefined" make.log | grep -v -i "epoc32/include\|/toolchain/sdk/include\|note:\|symbian-gcce-link" | head -60 || true
if [ $MRC -ne 0 ]; then echo "BUILD FAILED (make rc $MRC)"; exit 1; fi
test -f $TGT.exe && test -s $TGT.mif
cat > app_u8.pkg <<EOF
&EN
#{"ΔCam"},($UID3),$VER
%{"ΔOS team"}
:"ΔOS team"
[0x20022E6D],0,0,0,{"Symbian^3"}
(0x2001E61C),4,7,4,{"Qt"}
"$TGT.exe"-"!:\\sys\\bin\\$TGT.exe"
"$TGT.rsc"-"!:\\resource\\apps\\$TGT.rsc"
"$TGT.mif"-"!:\\resource\\apps\\$TGT.mif"
"${TGT}_reg.rsc"-"!:\\private\\10003a3f\\import\\apps\\${TGT}_reg.rsc"
"DeltaGrid-Vector-Regular.ttf"-"!:\\private\\E0DC0A01\\fonts\\DeltaGrid-Vector-Regular.ttf"
"DeltaGrid-Vector-Bold.ttf"-"!:\\private\\E0DC0A01\\fonts\\DeltaGrid-Vector-Bold.ttf"
""-"e:\\DCam\\dcam.ini",FN
EOF
{ printf '\xff\xfe'; iconv -f UTF-8 -t UTF-16LE app_u8.pkg; } > app.pkg
makesis app.pkg unsigned.sis
signsis unsigned.sis dcam.sis /sign/dcam_team.cer /sign/dcam_team.key
cmd=$(grep -o "/toolchain/sdk/bin/elf2e32_qtwrapper[^&]*" Makefile | head -1)
cmd=${cmd/--output=.\/$TGT.exe/--output=./${TGT}_unc.exe}
cmd=${cmd/--compressionmethod inflate/--compressionmethod none}
eval "$cmd" >/dev/null
ls -l dcam.sis
