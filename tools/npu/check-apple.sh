#!/bin/bash
# Run from repository root on a macOS GitHub Actions runner with Xcode 26+.
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/npu/check.py "$tmp/N2.mlmodel"
xcrun coremlcompiler compile "$tmp/N2.mlmodel" "$tmp"
test -d "$tmp/N2.mlmodelc"
xcrun --sdk iphoneos swiftc -typecheck -swift-version 5 -target arm64-apple-ios17.0 \
    -sdk "$(xcrun --sdk iphoneos --show-sdk-path)" app/Madeira/NeuralEngine/*.swift
# Validate actual CPU execution, dimensions and channel ordering on the runner.
cat > "$tmp/check.swift" <<'SWIFT'
import CoreML
import CoreVideo
import Foundation
let config = MLModelConfiguration()
config.computeUnits = .cpuOnly
let model = try MLModel(contentsOf: URL(fileURLWithPath:CommandLine.arguments[1]), configuration:config)
var pixel: CVPixelBuffer?
precondition(CVPixelBufferCreate(nil,1152,800,kCVPixelFormatType_32BGRA,nil,&pixel) == kCVReturnSuccess)
let input = pixel!
CVPixelBufferLockBaseAddress(input,[])
let bytes = CVPixelBufferGetBaseAddress(input)!.assumingMemoryBound(to: UInt32.self)
for y in 0..<800 {
    let line = bytes.advanced(by:y * CVPixelBufferGetBytesPerRow(input)/4)
    for x in 0..<1152 { line[x] = 0xff7c07e5 }
}
CVPixelBufferUnlockBaseAddress(input,[])
let features = try MLDictionaryFeatureProvider(dictionary:["low":MLFeatureValue(pixelBuffer:input)])
let result = try model.prediction(from:features).featureValue(for:"high")!.imageBufferValue!
precondition(CVPixelBufferGetWidth(result)==2304 && CVPixelBufferGetHeight(result)==1600)
precondition(CVPixelBufferGetPixelFormatType(result)==kCVPixelFormatType_32BGRA)
CVPixelBufferLockBaseAddress(result,.readOnly)
defer { CVPixelBufferUnlockBaseAddress(result,.readOnly) }
let ptr = CVPixelBufferGetBaseAddress(result)!.assumingMemoryBound(to: UInt8.self)
for y in 300...301 {
    for x in 400...401 {
        let i = y * CVPixelBufferGetBytesPerRow(result) + x * 4
        for (c,v) in [229,7,124].enumerated() { precondition(abs(Int(ptr[i+c])-v)<=2) }
    }
}
print("Core ML CPU smoke test passed")
SWIFT
xcrun --sdk macosx swift "$tmp/check.swift" "$tmp/N2.mlmodelc"
