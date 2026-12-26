import { readBytes, writeBytes } from "std/fs";
import { expect } from "std/testing";
import { DecodedVideoFrame, FfmpegFrameSequence, FfmpegTimeBase } from "std/media/ffmpeg";
import { encodeFramesToNut, ffmpegEncodeMuxBoundary, ffmpegInterruptFlag } from "std/media/ffmpeg/encode";

fn sample(pts: i64, seed: int): DecodedVideoFrame {
    let rgba: u8[] = [];
    for (let i = 0; i < 64; i += 1) {
        rgba.push(u8(seed + i));
        rgba.push(u8(128 - i));
        rgba.push(u8(255 - seed));
        rgba.push(u8(4 * i));
    }
    return new DecodedVideoFrame {
        width: 8, height: 8, timeBaseNumerator: 1, timeBaseDenominator: 30,
        pts: pts, rgba: rgba
    };
}

test "FFV1 preserves RGB and alpha, supports nonuniform PTS and stages bounded output" {
    const status = ffmpegEncodeMuxBoundary();
    if !status.symbolsPresent || !status.fieldsPresent { return Err(status.reason); }
    const seq = new FfmpegFrameSequence {
        width: 8, height: 8,
        timeBase: new FfmpegTimeBase { numerator: 1, denominator: 30 },
        frames: [sample(0, 10), sample(2, 100), sample(5, 180)]
    };
    let interrupt = ffmpegInterruptFlag()?;
    const path = "out.nut";
    const original: u8[] = [1, 2, 3];
    const _ = writeBytes(&path, &original)?;
    expect(encodeFramesToNut(&seq, &path, 1, &interrupt)).toBeErr();
    expect(readBytes(&path)?).toEqual(original);

    const report = encodeFramesToNut(&seq, &path, 65536, &interrupt)?;
    expect(report.framesEncoded).toBe(3);
    expect(report.packetsWritten).toBe(3);
    const published = readBytes(&path)?;
    expect(report.outputBytes).toBe(published.length);
    expect(encodeFramesToNut(&seq, &path, i64(report.outputBytes - 1), &interrupt)).toBeErr();
    expect(readBytes(&path)?).toEqual(published);
    expect(encodeFramesToNut(&seq, &path, i64(report.outputBytes), &interrupt)).toBeOk();

    interrupt.cancel();
    expect(encodeFramesToNut(&seq, &path, 65536, &interrupt)).toBeErr();
    expect(readBytes(&path)?).toEqual(published);
    interrupt.close()?;
}

test "a single pixel column does not need multiple horizontal slices" {
    const column = new DecodedVideoFrame {
        width: 1, height: 3, timeBaseNumerator: 1, timeBaseDenominator: 30,
        pts: 0, rgba: [255, 0, 0, 255, 0, 255, 0, 127, 0, 0, 255, 1]
    };
    const seq = new FfmpegFrameSequence {
        width: 1, height: 3,
        timeBase: new FfmpegTimeBase { numerator: 1, denominator: 30 },
        frames: [column]
    };
    let operation = ffmpegInterruptFlag()?;
    const result = encodeFramesToNut(&seq, "column.nut", 8192, &operation)?;
    expect(result.framesEncoded).toBe(1);
    operation.close()?;
}
