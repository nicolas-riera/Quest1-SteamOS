#!/bin/sh
# test_share as an Android application (test_share.c, "gpu"): it finds the layer through Android's own loader, and shares semaphores and an image
# with `test_share gpu @q1share compositor`, started first, outside Android. docs/lepton-prep.md has the steps on the headset.
#   test_share_apk.sh OUT.apk
# ANDROID_NDK, VULKAN_HEADERS and ABI as in build_android.sh; ANDROID_SDK: a folder with build-tools/ and platforms/; java.
set -e
cd "$(dirname "$0")"
: "${1:?OUT.apk}" "${ANDROID_NDK:?}" "${ANDROID_SDK:?}" "${VULKAN_HEADERS:=/root/Vulkan-Headers/include}"
ABI=${ABI:-aarch64}
case "$ABI" in aarch64) dir=arm64-v8a ;; *) dir=$ABI ;; esac
case "$1" in /* | ?:*) out=$1 ;; *) out=$OLDPWD/$1 ;; esac
BIN=$(echo "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin)
TOOLS=$(ls -d "$ANDROID_SDK"/build-tools/* | tail -1)
JAR=$(ls -d "$ANDROID_SDK"/platforms/android-3[0-9]/android.jar | tail -1)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
command -v cygpath >/dev/null && W=$(cygpath -m "$W")
mkdir -p "$W/lib/$dir"
"$BIN/clang" --target="$ABI-linux-android29" -std=gnu11 -O2 -Wall -fPIC -shared -DIN_AN_APP -I"$VULKAN_HEADERS" \
	-o "$W/lib/$dir/libtest_share.so" test_share.c -llog -landroid -ldl -Wl,-z,max-page-size=16384
cat > "$W/AndroidManifest.xml" <<'M'
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="org.quest1steamos.share" android:versionCode="1" android:versionName="1">
<uses-sdk android:minSdkVersion="29" android:targetSdkVersion="30"/>
<uses-permission android:name="android.permission.INTERNET"/>
<application android:label="test_share" android:hasCode="false" android:extractNativeLibs="true">
<activity android:name="android.app.NativeActivity" android:exported="true">
<meta-data android:name="android.app.lib_name" android:value="test_share"/>
<intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter>
</activity></application></manifest>
M
"$TOOLS/aapt2" link -o "$W/a.apk" -I "$JAR" --manifest "$W/AndroidManifest.xml"
(cd "$W" && jar uf0 a.apk "lib/$dir/libtest_share.so" 2>/dev/null || python3 -c '
import sys, zipfile
zipfile.ZipFile(sys.argv[1], "a").write(sys.argv[2])' a.apk "lib/$dir/libtest_share.so")
"$TOOLS/zipalign" -f 4 "$W/a.apk" "$W/b.apk"
[ -f "$W/k" ] || keytool -genkeypair -keystore "$W/k" -storepass android -alias t -keyalg RSA -validity 10000 -dname CN=test >/dev/null 2>&1
java -jar "$TOOLS/lib/apksigner.jar" sign --ks "$W/k" --ks-pass pass:android --out "$out" "$W/b.apk"
ls -la "$out"
