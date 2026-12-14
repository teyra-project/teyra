#!/bin/bash
# Run on macOS with Xcode and a compatible iOS Simulator runtime.
# Use a fresh device so the test never reads or alters an existing photo library.
set -euo pipefail
root="$(cd "$(dirname "$0")/../../.." && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/teyra-media.XXXXXX")"
device=""
cleanup() {
    if [[ -n "$device" ]]; then
        xcrun simctl shutdown "$device" >/dev/null 2>&1 || true
        xcrun simctl delete "$device"
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
cd "$work"
cat > Probe.swift <<'SWIFT'
import Foundation
import Photos
import ImageIO
import UIKit
import Darwin

@main
@MainActor final class Probe: UIResponder, UIApplicationDelegate {
    func application(_ application: UIApplication, configurationForConnecting connectingSceneSession: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let configuration = UISceneConfiguration(name: "Probe", sessionRole: connectingSceneSession.role)
        configuration.delegateClass = ProbeScene.self
        return configuration
    }
}

@MainActor final class ProbeScene: UIResponder, UIWindowSceneDelegate {
    var window: UIWindow?
    var count = 0
    typealias Object = [String: Any]

    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options connectionOptions: UIScene.ConnectionOptions) {
        let window = UIWindow(windowScene: scene as! UIWindowScene)
        window.rootViewController = UIViewController()
        window.makeKeyAndVisible()
        self.window = window
        Task { do { try await run() } catch { end("Error \(error)") } }
    }

    func end(_ result: String) -> Never {
        print(result)
        fflush(stdout)
        exit(result == "OK" ? 0 : 1)
    }

    func check(_ condition: Bool, _ context: String) {
        if !condition { end("FAIL: " + context) }
    }

    func call(_ input: Object) throws -> Object {
        let data = try JSONSerialization.data(withJSONObject: input)
        let text = String(decoding: data, as: UTF8.self)
        let reply = TeyraMediaBridge.call(text as NSString) as String
        guard let result = try JSONSerialization.jsonObject(with: Data(reply.utf8)) as? Object else { end("Bad response") }
        return result
    }

    func request(_ input: Object) async throws -> Object {
        count += 1
        let key = count
        var item = input
        item["request"] = key
        var result = try call(item)
        for _ in 0..<1500 {
            guard result["pending"] != nil else { return result }
            try await Task.sleep(nanoseconds: 10_000_000)
            result = try call(["op":"poll", "request":key])
        }
        end("Timeout for \(input)")
    }

    func decode(_ folder: URL) async throws {
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        let source = UIGraphicsImageRenderer(size: CGSize(width: 8, height: 4), format: format).image { _ in
            UIColor.red.withAlphaComponent(0.5).setFill()
            UIRectFill(CGRect(x: 0, y: 0, width: 8, height: 2))
            UIColor.blue.setFill()
            UIRectFill(CGRect(x: 0, y: 2, width: 8, height: 2))
        }
        let input = folder.appendingPathComponent("source.img")
        let output = folder.appendingPathComponent("image.rgba")
        let instruction: Object = ["op":"decodeImage", "width":8, "height":8, "fit":"contain","directory":folder.path]
        try source.pngData()!.write(to: input)
        let good = try await request(instruction)
        check(good.isEmpty, "decode \(good)")
        let pixels = try Data(contentsOf: output)
        check(pixels.count == 8 * 8 * 4 && pixels[3] == 0 && pixels[64] == 255 && (127...128).contains(pixels[67])
              && pixels[130] == 255 && pixels[131] == 255 && pixels[255] == 0, "straight alpha and transparent margins \(Array(pixels))")
        try FileManager.default.removeItem(at: output)
        guard let writer = CGImageDestinationCreateWithURL(input as CFURL, "public.jpeg" as CFString, 1, nil) else {
            end("JPEG writer")
        }
        CGImageDestinationAddImage(writer, source.cgImage!, [kCGImagePropertyOrientation:6] as CFDictionary)
        check(CGImageDestinationFinalize(writer), "EXIF fixture")
        let rotated = try await request(instruction)
        check(rotated.isEmpty, "EXIF decode \(rotated)")
        let jpeg = try Data(contentsOf: output)
        check(jpeg[3] == 0 && jpeg[11] == 255 && jpeg[27] == 0 && jpeg[235] == 255, "EXIF orientation")
        try FileManager.default.removeItem(at: output)
        var oversize = instruction
        oversize["width"] = 2049
        let rejected = try await request(oversize)
        check(rejected["error"] as? String == "tooLarge", "oversized image")
        try Data("invalid".utf8).write(to: input)
        let invalid = try await request(instruction)
        check(invalid["error"] as? String == "unsupported", "invalid file")
        try FileManager.default.removeItem(at: input)
    }

    func run() async throws {
        try await Task.sleep(nanoseconds: 800_000_000)
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: false)
        try await decode(folder)
        let bridge = NSClassFromString("TeyraMediaBridge") as? NSObject.Type
        check(bridge?.responds(to: NSSelectorFromString("call:")) == true, "missing ObjC selector")
        let access = try call(["op":"access"])
        if ProcessInfo.processInfo.arguments.contains("--denied") {
            let rejected = try await request(["op":"page", "photos":true,"videos":true, "limit":2])
            check(access["photos"] as? String == "denied" && rejected["error"] as? String == "denied", "no photos permission")
            try FileManager.default.removeItem(at: folder)
            end("OK")
        }
        check(access["photos"] as? String == "granted", "permissions")
        _ = try call(["op":"watch", "enabled":true])
        let albums = try await request(["op":"albums"])
        check(albums["items"] is [Object], "albums \(albums)")
        let first = try await request(["op":"page", "photos":true, "videos":false, "limit":1])
        guard let cursor = first["cursor"] as? String, !cursor.isEmpty,
              let image = (first["items"] as? [Object])?.first, let id = image["id"] as? String else {
            end("No image \(first)")
        }
        let second = try await request(["op":"page", "photos":true, "videos":false, "limit":1, "cursor":cursor])
        guard let other = (second["items"] as? [Object])?.first, let next = other["id"] as? String, next != id else {
            end("Second failed \(second)")
        }
        let movies = try await request(["op":"page", "photos":false, "videos":true, "limit":10])
        guard let video = (movies["items"] as? [Object])?.first, let movieID = video["id"] as? String,
              let duration = video["durationMs"] as? Int, duration > 0 else { end("No movie \(movies)") }
        let stale = try await request(["op":"page", "photos":false, "videos":true, "limit":1, "cursor":cursor])
        check(stale["error"] as? String == "stale", "stale")
        for item in [id, movieID] {
            let result = try await request(["op":"thumbnail","directory":folder.path,"id":item,"width":52,"height":36,"fit":"cover"])
            let path = folder.appendingPathComponent("thumb.jpg")
            check(UIImage(contentsOfFile: path.path)?.size == CGSize(width:52,height:36), "thumb \(result)")
            try FileManager.default.removeItem(at: path)
            let direct = try await request(["op":"thumbnail","directory":folder.path,"id":item,"width":52,"height":36,"fit":"cover","rgba":true])
            let output = folder.appendingPathComponent("image.rgba")
            let rgba = try Data(contentsOf: output)
            check(direct.isEmpty && rgba.count == 52*36*4, "direct rgba thumbnail")
            try FileManager.default.removeItem(at: output)
        }
        let export: Object = ["op":"materialize","directory":folder.path,"ids":[movieID, id, next],
                              "maximumFileBytes":1_073_741_824, "maximumTotalBytes":1_073_741_824]
        var huge = export
        huge["maximumFileBytes"] = 16
        let limited = try await request(huge)
        check(limited["error"] as? String == "tooLarge" && limited["id"] as? String == movieID, "tooLarge \(limited)")
        try FileManager.default.removeItem(at: folder.appendingPathComponent("item-0"))
        let materialized = try await request(export)
        guard let files = materialized["files"] as? [String], files.count == 3 else { end("Export failed \(materialized)") }
        check(files[0].hasPrefix("0.") && files[2].hasPrefix("2."), "order")
        check(UIImage(contentsOfFile: folder.appendingPathComponent("item-1").path) != nil, "image")
        let localMovie = try Data(contentsOf: folder.appendingPathComponent("item-0"))
        check(String(decoding: localMovie.dropFirst(4).prefix(4), as: UTF8.self) == "ftyp", "video")
        _ = try call(["op":"page","request":100,"photos":true,"videos":true,"limit":3])
        _ = try call(["op":"cancel","request":100])
        let cancelled = try call(["op":"poll","request":100])
        check(cancelled["error"] as? String == "notFound", "cancel")
        let absent = try await request(["op":"openCamera","session":11, "facing":"front"])
        check(absent["error"] as? String == "unavailable", "no camera permission text \(absent)")
        let before = try call(["op":"access"])["revision"] as? Int
        try await PHPhotoLibrary.shared().performChanges {
            PHAssetCollectionChangeRequest.creationRequestForAssetCollection(withTitle: "Teyra Probe")
        }
        var after = before
        for _ in 0..<50 {
            try await Task.sleep(nanoseconds: 100_000_000)
            after = try call(["op":"access"])["revision"] as? Int
            if before != after { break }
        }
        check(before != after, "No revision change \(String(describing: before)) \(String(describing: after))")
        let invalidated = try await request(["op":"page","photos":true,"videos":false,"limit":1,"cursor":cursor])
        check(invalidated["error"] as? String == "stale", "old cursor after library change")
        _ = try call(["op":"watch","enabled":false])
        try FileManager.default.removeItem(at: folder)
        end("OK")
    }
}
SWIFT
mkdir -p Probe.app
cat > Probe.app/Info.plist <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>dev.teyra.MediaProbe</string>
<key>CFBundleExecutable</key><string>Probe</string>
<key>CFBundleName</key><string>Probe</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>1</string>
<key>CFBundleShortVersionString</key><string>1</string>
<key>UILaunchScreen</key><dict/>
<key>UIApplicationSceneManifest</key><dict><key>UIApplicationSupportsMultipleScenes</key><false/></dict>
<key>NSPhotoLibraryUsageDescription</key><string>Read test images</string>
</dict></plist>
PLIST
sed -e '/^@main$/d' "$root/compiler/create/mobile_templates/ios_swift.te.in" > ProbeHost.swift
xcrun --sdk iphonesimulator swiftc -swift-version 5 -target "$(uname -m)-apple-ios15.0-simulator" -sdk "$(xcrun --sdk iphonesimulator --show-sdk-path)" -module-cache-path "$work/ModuleCache" -parse-as-library Probe.swift ProbeHost.swift -o Probe.app/Probe > build.log 2>&1 || { cat build.log; exit 1; }
codesign -s - -f Probe.app

device="$(xcrun simctl create "Teyra media probe" "${TEYRA_SIMULATOR_TYPE:-com.apple.CoreSimulator.SimDeviceType.iPhone-17}")"
xcrun simctl bootstatus "$device" -b
xcrun simctl addmedia "$device" "$root/fixtures/media/picker-short.mp4" "$root/fixtures/media/red-2x2.png" \
    "$root/fixtures/jpeg-color-regions.jpg"
xcrun simctl install "$device" Probe.app
for mode in grant revoke; do
    xcrun simctl privacy "$device" "$mode" photos dev.teyra.MediaProbe
    argument=--denied
    if [[ "$mode" == grant ]]; then argument=--granted; fi
    xcrun simctl launch --console "$device" dev.teyra.MediaProbe "$argument" | tee "$mode.log"
    grep -qx OK "$mode.log"
done
