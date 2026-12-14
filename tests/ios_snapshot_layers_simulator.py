#!/usr/bin/env python3
"""Test the actual generated iOS transition layers in a disposable simulator."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
from uuid import UUID


ROOT = Path(__file__).resolve().parents[1]
TEMPLATE = ROOT / "compiler/create/mobile_templates/ios_swift.te.in"

PROBE = """
@main
struct Probe {
    @MainActor static func main() {
        let host = UIView()
        let image = UIGraphicsImageRenderer(size: CGSize(width: 20, height: 20)).image { c in
            c.fill(CGRect(x: 0, y: 0, width: 20, height: 20))
        }.cgImage!
        let bounds = CGRect(x: 10, y: 30, width: 40, height: 40)
        let clip = CGRect(x: 5, y: 15, width: 60, height: 80)
        let curve = CGRect(x: 0.24, y: 0.12, width: 0.16, height: 1)
        let origin = bounds.offsetBy(dx: 100, dy: 0)
        let key = "teyra.motion"

        func paint(_ value: Double = 0.75) {
            TeyraSnapshotLayers.paint(host, image: image, bounds: bounds, clip: clip, radius: 5, opacity: value)
        }
        func schedule(_ anchor: Double, _ delay: Double = 0.2, _ span: Double = 1) -> Double {
            TeyraSnapshotLayers.animate(host, from: origin, curve: curve, opacity: 0,
                delay: delay, duration: span, start: anchor)
        }
        func finish() { TeyraSnapshotLayers.finish(host) }
        func pixels(_ index: Int) -> CALayer { host.layer.sublayers![index].sublayers!.first! }

        // Two screens started in one paint pass must share the same clock.
        paint()
        let start = schedule(0)
        paint()
        precondition(schedule(0, 0) == start && start > 0)
        finish()
        let incoming = pixels(0)
        let outgoing = pixels(1)
        let animation = incoming.animation(forKey: key)!
        precondition(incoming.opacity == 0 && outgoing.opacity == 0.75)
        precondition(incoming.frame == bounds.offsetBy(dx: -clip.minX, dy: -clip.minY))
        precondition(outgoing.animation(forKey: key) != nil)

        // Unrelated draws must not replace the render server's animation.
        for _ in 0..<3 {
            paint()
            precondition(schedule(start) == start)
            finish()
            precondition(pixels(0) === incoming && incoming.animation(forKey: key) === animation)
            precondition(host.layer.sublayers?.count == 1)
            precondition(outgoing.animation(forKey: key) == nil && outgoing.contents == nil)
        }

        // A new duration or target must replace it. A dropped animation
        // (e.g. after suspension) must be recreated with the old time origin.
        paint()
        _ = schedule(start, 0.2, 0.8)
        finish()
        precondition(incoming.animation(forKey: key)?.duration == 0.8)
        incoming.removeAnimation(forKey: key)
        paint()
        _ = schedule(start, 0.2, 0.8)
        finish()
        precondition(incoming.animation(forKey: key)?.beginTime == animation.beginTime)
        paint(0.5)
        _ = schedule(start, 0.2, 0.8)
        finish()
        let group = incoming.animation(forKey: key) as! CAAnimationGroup
        let fade = group.animations!.last as! CABasicAnimation
        precondition((fade.toValue as? NSNumber)?.floatValue == 0.5)

        // Identical geometry with no schedule hands control back to a drag.
        paint(0.5)
        finish()
        precondition(incoming.animation(forKey: key) == nil && incoming.opacity == 0.5)
        finish()
        precondition(host.layer.sublayers?.isEmpty ?? true)
        precondition(incoming.contents == nil)
        print("iOS transition layer tests passed")
    }
}
"""


def tool(*args, timeout=120):
    return subprocess.check_output(["xcrun", *args], text=True, timeout=timeout).strip()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device-type", default=os.getenv(
        "TEYRA_IOS_DEVICE_TYPE", "com.apple.CoreSimulator.SimDeviceType.iPhone-17"))
    parser.add_argument("--runtime", default=os.getenv(
        "TEYRA_IOS_RUNTIME", "com.apple.CoreSimulator.SimRuntime.iOS-27-2"))
    args = parser.parse_args()
    text = TEMPLATE.read_text()
    start = text.index("@MainActor\n@objc(TeyraSnapshotLayers)")
    end = text.index("@main\nstruct TeyraMobileApp", start)
    with tempfile.TemporaryDirectory(prefix="teyra-ios-layers-") as scratch:
        work = Path(scratch)
        source, probe = work / "Layers.swift", work / "probe"
        source.write_text("import UIKit\n" + text[start:end] + PROBE)
        sdk = tool("--sdk", "iphonesimulator", "--show-sdk-path")
        tool("--sdk", "iphonesimulator", "swiftc", "-parse-as-library", "-module-cache-path",
             work / "module-cache", "-target", "arm64-apple-ios15.0-simulator", "-sdk", sdk,
             source, "-o", probe)
        device = str(UUID(tool("simctl", "create", "Teyra transition layers",
                               args.device_type, args.runtime))).upper()
        try:
            tool("simctl", "boot", device)
            tool("simctl", "bootstatus", device, "-b", timeout=240)
            print(tool("simctl", "spawn", device, probe, timeout=30))
        finally:
            subprocess.run(["xcrun", "simctl", "shutdown", device], capture_output=True, timeout=60)
            tool("simctl", "delete", device)


if __name__ == "__main__":
    main()
