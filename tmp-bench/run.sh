#!/bin/bash
# dočasné měření, neslučovat
set -x
sysctl -n machdep.cpu.brand_string hw.ncpu; sw_vers
fw="$PWD/dist/PictureViewer.app/Contents/Frameworks"
export QT_QPA_PLATFORM=offscreen PV_TEST_HW_DECODING=1 PV_REQUIRE_AV1=1 QT_LOGGING_RULES="qt.multimedia.playbackengine.codec=true;qt.multimedia.ffmpeg.hwaccel=true"
t=build/macos-package/tests/gui_video_tests
echo "### original Qt avcodec"; mkdir orig-run; cp "$fw"/lib{avformat,avutil,swresample,swscale}*.dylib orig-run/; cp orig/libavcodec.63.dylib orig-run/
DYLD_LIBRARY_PATH="$PWD/orig-run" $t samplesShowCorrectPicture:av1-8bit.webm 2>&1 | grep -E "decoder|PASS|FAIL|codec context|format" | sort | uniq -c | head -20
echo "### packaged"; DYLD_LIBRARY_PATH="$fw" $t samplesShowCorrectPicture:av1-8bit.webm 2>&1 | grep -E "decoder|PASS|FAIL|codec context" | sort | uniq -c
echo "### rosetta"; if arch -x86_64 /usr/bin/true; then DYLD_LIBRARY_PATH="$fw" arch -x86_64 /usr/bin/env DYLD_LIBRARY_PATH="$fw" $t 2>/dev/null | grep -E "^(PASS|FAIL|SKIP|Tot)"; fi
for v in orig-run packaged; do d="$PWD/orig-run"; [ $v = packaged ] && d="$fw"
echo "### h264/hevc/vp9 with $v"
for f in h264.mp4 hevc-10bit.mp4 vp9.mkv; do DYLD_LIBRARY_PATH="$d" $t samplesShowCorrectPicture:$f 2>&1 | grep -E "Failed setup|Selected format|found decoder|^PASS.*samples|^FAIL" | sed -E 's/0x[0-9a-f]+/PTR/' | sort | uniq -c; done; done
brew install ffmpeg >/dev/null 2>&1; B="$(brew --prefix ffmpeg)"
"$B/bin/ffmpeg" -v error -y -f lavfi -i "testsrc2=s=1920x1080:r=60:d=10,noise=alls=12:allf=t" -c:v libsvtav1 -preset 9 -b:v 12M -pix_fmt yuv420p clip8.ivf 2>&1 | tail -3
"$B/bin/ffmpeg" -v error -y -f lavfi -i "testsrc2=s=1920x1080:r=60:d=10,noise=alls=12:allf=t" -c:v libsvtav1 -preset 9 -b:v 12M -pix_fmt yuv420p10le clip10.ivf 2>&1 | tail -3
ls -l clip*.ivf
clang -O2 -arch arm64 -arch x86_64 -I"$B/include" tmp-bench/bench.c -o bench "$fw/libavcodec.63.dylib" "$fw/libavutil.61.dylib"
export DYLD_LIBRARY_PATH="$fw"
for i in clip8.ivf clip10.ivf; do ./bench $i; ./bench $i; ./bench $i 1; arch -x86_64 /usr/bin/env DYLD_LIBRARY_PATH="$fw" ./bench $i; done
