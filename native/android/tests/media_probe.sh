#!/bin/bash
# Run only on a disposable Android emulator. This fixture creates synthetic
# MediaStore entries and grants the test app media and camera permissions.
# Usage: ANDROID_HOME=... TEYRA=... media_probe.sh emulator-5554
set -euo pipefail
serial="${1:?supply an emulator serial}"
[[ "$serial" =~ ^emulator-[0-9]+$ ]] || exit 2
here=$(cd "$(dirname "$0")" && pwd)
compiler="${TEYRA:-$here/../../../bin/teyra}"
sdk="${ANDROID_HOME:?set ANDROID_HOME}"
export PATH="$sdk/build-tools/35.0.0:$sdk/platform-tools:$PATH"
probe() { adb -s "$serial" "$@"; }
[[ "$(probe shell getprop ro.kernel.qemu | tr -d '\r')" == "1" ]] || exit 2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"$compiler" build "$here/emit_media_probe.te" -o "$tmp/emit"
"$tmp/emit" "$tmp"
cd "$tmp"
mkdir assets
ffmpeg -hide_banner -loglevel error -f lavfi -i color=c=blue:s=160x120:d=1 -c:v libx264 assets/sample.mp4
cat > AndroidManifest.xml <<'XML'
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="dev.teyra.mediafixture">
    <uses-sdk android:minSdkVersion="33" android:targetSdkVersion="35" />
    <uses-permission android:name="android.permission.READ_MEDIA_IMAGES" />
    <uses-permission android:name="android.permission.READ_MEDIA_VIDEO" />
    <uses-permission android:name="android.permission.READ_MEDIA_VISUAL_USER_SELECTED" />
    <uses-permission android:name="android.permission.CAMERA" />
    <application android:debuggable="true" android:label="Teyra Media">
        <activity android:name="dev.teyra.runtime.Probe" android:exported="true"/>
    </application>
</manifest>
XML
cat > Probe.java <<'JAVA'
package dev.teyra.runtime;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.content.ContentValues;
import android.net.Uri;
import android.provider.MediaStore;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import java.io.*;
import org.json.*;
import static dev.teyra.runtime.TeyraMediaBridge.*;

public class Probe extends Activity {
    private TeyraMediaBridge bridge;
    private static final String TAG = "TeyraMediaProbe";
    private int sequence = 0;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        setContentView(new android.widget.FrameLayout(this));
        bridge = new TeyraMediaBridge(this);
        new Thread(() -> {
            try {
                Thread.sleep(500);
                verify();
                Log.i(TAG, "ALL PASS, request system back");
            } catch (Throwable e) { Log.e(TAG,"FAIL",e); }
        }).start();
    }
    @Override protected void onResume() { super.onResume(); bridge.resume(); }
    @Override protected void onStop() { bridge.background(); Log.i(TAG,"STOP"); super.onStop(); }
    @Override protected void onDestroy() { bridge.destroy(); Log.i(TAG,"DESTROY"); super.onDestroy(); }
    @Override public void onRequestPermissionsResult(int code,String[] permissions,int[] grantResults) {
        super.onRequestPermissionsResult(code,permissions,grantResults);
        if (code <= 65535 || !bridge.permissionResult(code)) throw new AssertionError("permission routing");
    }
    private JSONObject call(JSONObject args) throws Exception { return new JSONObject(bridge.call(args.toString())); }
    private JSONObject run(JSONObject args) throws Exception {
        int request = ++sequence;
        JSONObject result = call(args.put("request",request));
        for (int i = 0; result.optBoolean("pending"); i++) {
            if (i>2500) throw new Exception("timeout " + args);
            Thread.sleep(25);
            result = call(object("request",request,"op","poll"));
        }
        Log.i(TAG,args.getString("op")+" returned "+result.toString().substring(0,Math.min(250,result.toString().length())));
        return result;
    }
    private JSONObject ok(JSONObject args) throws Exception {
        JSONObject result = run(args);
        if (result.has("error")) throw new Exception(args + " failed " + result);
        return result;
    }
    private static void check(boolean b) throws Exception { if (!b) throw new Exception("assertion failed"); }
    private void seed(int n) throws Exception {
        ContentValues cv = new ContentValues();
        cv.put("_display_name","Test" + n + ".jpg");
        cv.put("mime_type","image/jpeg");
        cv.put("relative_path","Pictures/Teyra/" + (n%2));
        cv.put("is_pending",1);
        Uri uri = getContentResolver().insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv);
        Bitmap b = Bitmap.createBitmap(320+n,240+n,Bitmap.Config.ARGB_8888);
        b.eraseColor(0xff000000 + n*10000);
        try (OutputStream os = getContentResolver().openOutputStream(uri)) { check(b.compress(Bitmap.CompressFormat.JPEG,95,os)); }
        cv.clear();
        cv.put("is_pending",0);
        getContentResolver().update(uri,cv,null,null);
    }
    private String workspace(String name) throws Exception {
        File dir = new File(getCacheDir(),name+"-"+System.nanoTime());
        check(dir.mkdir());
        return dir.getCanonicalPath();
    }
    private void seedVideo() throws Exception {
        ContentValues cv = new ContentValues();
        cv.put("_display_name", "video.mp4");
        cv.put("mime_type", "video/mp4");
        cv.put("relative_path", "Movies/Teyra");
        cv.put("is_pending", 1);
        Uri uri = getContentResolver().insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, cv);
        try (InputStream in = getAssets().open("sample.mp4");
             OutputStream out = getContentResolver().openOutputStream(uri)) {
            byte[] buffer = new byte[8192];
            for (int n; (n = in.read(buffer)) != -1;) out.write(buffer, 0, n);
        }
        cv.clear();
        cv.put("is_pending", 0);
        getContentResolver().update(uri, cv, null, null);
    }
    private JSONObject page(String cursor) { return object("op","page","limit",2,"cursor",cursor,"photos",true,"videos",true,"album",""); }
    private void verify() throws Exception {
        Log.i(TAG,"access " + call(object("op","access")));
        check(!bridge.permissionResult(0xffff));
        JSONObject permissions=ok(object("op","requestAccess","photos",true,"videos",true));
        check(permissions.getString("photos").equals("granted"));
        call(object("op","watch","enabled",true));
        int before=call(object("op","access")).getInt("revision");
        seedVideo();
        for (int i=0; i<4; i++) seed(i);
        Thread.sleep(800);
        check(before < call(object("op","access")).getInt("revision"));
        check(ok(object("op","albums")).getJSONArray("items").length() >= 2);
        JSONObject first=ok(page(""));
        JSONObject second=ok(page(first.getString("cursor")));
        String a=first.getJSONArray("items").getJSONObject(0).getString("id");
        String b=second.getJSONArray("items").getJSONObject(0).getString("id");
        check(!a.equals(b));
        JSONObject video=ok(page("").put("photos",false)).getJSONArray("items").getJSONObject(0);
        check(video.getString("kind").equals("video") && video.getLong("durationMs")>0);
        String clip = video.getString("id");
        ok(object("op","thumbnail","id",clip,"width",90,"height",120,"fit","contain",
            "directory",workspace("poster")));
        String thumb=workspace("thumb");
        ok(object("op","thumbnail","id",a,"width",128,"height",80,"fit","cover","directory",thumb));
        Bitmap bitmap=BitmapFactory.decodeFile(thumb+"/thumb.jpg");
        check(bitmap.getWidth()==128 && bitmap.getHeight()==80);
        String rgba=workspace("rgba");
        ok(object("op","thumbnail","id",a,"width",128,"height",80,"fit","cover","directory",rgba,"rgba",true));
        check(new File(rgba,"image.rgba").length()==128*80*4);
        String decode=workspace("decode");
        Bitmap alpha=Bitmap.createBitmap(16,8,Bitmap.Config.ARGB_8888);
        alpha.eraseColor(0x80ff0000);
        try(OutputStream out = new FileOutputStream(new File(decode,"source.img"))) { alpha.compress(Bitmap.CompressFormat.PNG,100,out); }
        ok(object("op","decodeImage","width",64,"height",64,"fit","contain","directory",decode));
        byte[] result=java.nio.file.Files.readAllBytes(new File(decode,"image.rgba").toPath());
        int center=(32*64+32)*4;
        check(result.length==64*64*4 && result[3]==0 && result[center]==-1 && result[center+3]==-128);
        String rotated=workspace("rotated");
        File photoInput=new File(rotated,"source.img");
        try(OutputStream out = new FileOutputStream(photoInput)){alpha.compress(Bitmap.CompressFormat.JPEG,100,out);}
        android.media.ExifInterface exif=new android.media.ExifInterface(photoInput);
        exif.setAttribute("Orientation","6");
        exif.saveAttributes();
        ok(object("op","decodeImage","width",64,"height",64,"fit","contain","directory",rotated));
        result=java.nio.file.Files.readAllBytes(new File(rotated,"image.rgba").toPath());
        check(result[32*4+3]==-1 && result[32*64*4+3]==0);
        String directory=workspace("items");
        JSONObject batch=object("op","materialize","directory",directory,"ids",new JSONArray().put(b).put(a),
            "maximumFileBytes",200000,"maximumTotalBytes",400000);
        check(ok(batch).getJSONArray("files").length()==2);
        check(BitmapFactory.decodeFile(directory+"/item-0").getWidth()==second.getJSONArray("items").getJSONObject(0).getInt("width"));
        check(BitmapFactory.decodeFile(directory+"/item-1").getWidth()==first.getJSONArray("items").getJSONObject(0).getInt("width"));
        JSONObject mixed=ok(batch.put("directory",workspace("mixed")).put("ids",new JSONArray().put(clip).put(a)));
        check(mixed.getJSONArray("files").getString(0).endsWith(".mp4"));
        check(mixed.getJSONArray("files").getString(1).endsWith(".jpg"));
        check(run(batch.put("maximumFileBytes",1)).getString("error").equals("tooLarge"));
        check(run(batch.put("ids",new JSONArray().put("p99999999999"))).getString("error").equals("notFound"));
        seed(4);
        Thread.sleep(800);
        check(run(page(first.getString("cursor"))).getString("error").equals("stale"));
        int id = ++sequence;
        call(page("").put("request",id));
        call(object("op","cancel","request",id));
        check(call(object("op","poll","request",id)).getString("error").equals("cancelled"));
        int abandoned = ++sequence;
        call(object("op","openCamera","request",abandoned,"session",69,"facing","back"));
        Thread.sleep(450);
        call(object("op","cancel","request",abandoned));
        Thread.sleep(500);
        ok(object("op","openCamera","session",70,"facing","back"));
        call(object("op","preview","session",70,"x",12,"y",12,"width",220,"height",320,"scale",2));
        Thread.sleep(500);
        String snap = workspace("snap");
        ok(object("op","capturePhoto","session",70,"directory",snap));
        Bitmap photo = BitmapFactory.decodeFile(snap + "/item-0");
        check(photo!=null);
        Log.i(TAG,"photo " + photo.getWidth() + "x" + photo.getHeight());
        ok(object("op","switchCamera","session",70));
        Thread.sleep(600);
        ok(object("op","capturePhoto","session",70,"directory",workspace("snap2")));
        call(object("op","close","session",70));
        Thread.sleep(600);
        ok(object("op","openCamera","session",72,"facing","front"));
    }
}
JAVA
SDK="$ANDROID_HOME/platforms/android-35/android.jar"
javac --release 17 -cp "$SDK" -d classes *.java
jar cf probe.jar -C classes .
d8 --min-api 33 --lib "$SDK" probe.jar
aapt package -f -M AndroidManifest.xml -I "$SDK" -A assets -F unsigned.apk
aapt add unsigned.apk classes.dex
zipalign 4 unsigned.apk aligned.apk
keytool -genkeypair -alias debug -dname "CN=Test" -keyalg RSA -keystore debug.keystore \
  -storepass testkey -keypass testkey -validity 1
apksigner sign --ks debug.keystore --ks-pass pass:testkey --out test.apk aligned.apk
probe install -g test.apk
trap 'probe uninstall dev.teyra.mediafixture || true; rm -rf "$tmp"' EXIT
probe shell am start -W -n dev.teyra.mediafixture/dev.teyra.runtime.Probe
pid=$(probe shell pidof dev.teyra.mediafixture | tr -d '\r')
for ((n=0; n<60; n++)); do
    probe logcat --pid="$pid" -d -s TeyraMediaProbe > events.log
    if grep -q 'ALL PASS' events.log; then
        probe shell input keyevent KEYCODE_BACK
        sleep 1
        probe logcat --pid="$pid" -d -s TeyraMediaProbe > events.log
        grep -q 'STOP' events.log
        grep -q 'DESTROY' events.log
        cat events.log
        exit 0
    fi
    if grep -q 'FAIL' events.log; then break; fi
    sleep 1
done
cat events.log >&2
exit 1
