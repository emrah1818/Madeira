import Foundation
import CoreML
import CoreVideo
import Metal
import MetalFX
import UIKit
import os

private struct ProbeError: LocalizedError {
    let errorDescription: String?
    init(_ message: String) { errorDescription = message }
}

private func need<T>(_ value: T?) throws -> T {
    guard let value else { throw ProbeError("Resource unavailable") }
    return value
}

private struct Sample {
    let total, input, compute, output: Double
}

private func nowMS() -> Double { ProcessInfo.processInfo.systemUptime * 1000 }

private func footprint() -> Double? {
    var info = task_vm_info_data_t()
    var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.stride / 4)
    let result = withUnsafeMutablePointer(to: &info) {
        $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
            task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
        }
    }
    return result == KERN_SUCCESS ? Double(info.phys_footprint) / 1048576 : nil
}

private func checkBudget() throws {
    try Task.checkCancellation()
    let thermal = ProcessInfo.processInfo.thermalState
    guard thermal != .serious && thermal != .critical else { throw ProbeError("Thermal stop") }
    guard os_proc_available_memory() > 512 * 1024 * 1024 else { throw ProbeError("Low memory headroom") }
}

// The CVMetalTexture must outlive the completed GPU commands.
private final class Surface {
    let pixel: CVPixelBuffer
    let wrapper: CVMetalTexture
    let texture: MTLTexture

    init(_ cache: CVMetalTextureCache, _ w: Int, _ h: Int) throws {
        var buffer: CVPixelBuffer?
        let attrs: [String: Any] = [kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any](),
                                    kCVPixelBufferMetalCompatibilityKey as String: true]
        guard CVPixelBufferCreate(nil,w,h,kCVPixelFormatType_32BGRA,attrs as CFDictionary,&buffer) == kCVReturnSuccess
        else { throw ProbeError("Pixel buffer allocation failed") }
        let px = try need(buffer)
        var ref: CVMetalTexture?
        guard CVMetalTextureCacheCreateTextureFromImage(nil,cache,px,nil,.bgra8Unorm,w,h,0,&ref) == kCVReturnSuccess
        else { throw ProbeError("CV Metal mapping failed") }
        let view = try need(ref)
        pixel = px
        wrapper = view
        texture = try need(CVMetalTextureGetTexture(view))
    }
}

private final class Probe {
    let device: MTLDevice
    let queue: MTLCommandQueue
    let cache: CVMetalTextureCache
    let source, output: MTLTexture
    static let w = 1152, h = 800

    static func rgb(_ x: Int, _ y: Int) -> (Int,Int,Int) {
        let v = ((x + 2*y) / 31 + y / 75) % 2 == 0 ? 220 : 30
        return (v, (x / 8) % 256, (y / 7) % 256)
    }

    init() throws {
        let d = try need(MTLCreateSystemDefaultDevice())
        device = d
        queue = try need(d.makeCommandQueue())
        var ref: CVMetalTextureCache?
        CVMetalTextureCacheCreate(nil,nil,d,nil,&ref)
        cache = try need(ref)
        let w = Self.w, h = Self.h
        let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: w, height: h, mipmapped: false)
        desc.storageMode = .shared
        desc.usage = [.shaderRead]
        source = try need(d.makeTexture(descriptor: desc))
        desc.width = 2*w
        desc.height = 2*h
        desc.storageMode = .private
        desc.usage = [.shaderRead,.shaderWrite,.renderTarget]
        output = try need(d.makeTexture(descriptor: desc))
        var bytes = [UInt8](repeating: 255, count: w*h*4)
        for y in 0..<h {
            for x in 0..<w {
                let i = (y*w+x)*4
                let a = Self.rgb(x*2,y*2), b = Self.rgb(x*2+1,y*2)
                let c = Self.rgb(x*2,y*2+1), e = Self.rgb(x*2+1,y*2+1)
                bytes[i] = UInt8((a.2+b.2+c.2+e.2)/4)
                bytes[i+1] = UInt8((a.1+b.1+c.1+e.1)/4)
                bytes[i+2] = UInt8((a.0+b.0+c.0+e.0)/4)
            }
        }
        bytes.withUnsafeBytes { source.replace(region: MTLRegionMake2D(0,0,w,h), mipmapLevel: 0,
                                               withBytes: $0.baseAddress!, bytesPerRow: w*4) }
    }

    // Only the detached benchmark waits. Never use these fences in live Present.
    func gpu(_ encode: (MTLCommandBuffer) throws -> Void) throws {
        let cmd = try need(queue.makeCommandBuffer())
        try encode(cmd)
        cmd.commit()
        cmd.waitUntilCompleted()
        guard cmd.status == .completed else { throw ProbeError("Metal command failed") }
    }

    func copy(_ src: MTLTexture, _ dst: MTLTexture) throws {
        try gpu { cmd in
            let e = try need(cmd.makeBlitCommandEncoder())
            e.copy(from: src, to: dst)
            e.endEncoding()
        }
    }

    func quality() throws -> Double {
        let w = 2*Self.w, h = 2*Self.h
        let buffer = try need(device.makeBuffer(length: w*h*4, options: .storageModeShared))
        try gpu { cmd in
            let e = try need(cmd.makeBlitCommandEncoder())
            e.copy(from: output, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(x:0,y:0,z:0),
                   sourceSize: MTLSize(width:w,height:h,depth:1), to: buffer, destinationOffset: 0,
                   destinationBytesPerRow: w*4, destinationBytesPerImage: w*h*4)
            e.endEncoding()
        }
        let bytes = buffer.contents().assumingMemoryBound(to: UInt8.self)
        var sum = 0.0, count = 0
        for y in stride(from: 0,to: h,by: 7) {
            for x in stride(from: 0,to: w,by: 7) {
                let i = (y*w+x)*4, c = Self.rgb(x,y)
                let b = Int(bytes[i])-c.2, g = Int(bytes[i+1])-c.1, r = Int(bytes[i+2])-c.0
                sum += Double(b*b + g*g + r*r)
                count += 3
            }
        }
        return 10 * log10(65025 * Double(count) / max(sum,0.000001))
    }

    func measure(base: Double?, frame: () throws -> Sample) throws -> String {
        var samples = [Sample]()
        var peak = footprint()
        for index in 0..<33 {
            try checkBudget()
            let sample = try autoreleasepool { try frame() }
            if index >= 3 { samples.append(sample) }
            if let value = footprint() { peak = max(peak ?? value,value) }
        }
        func p(_ key: KeyPath<Sample,Double>, _ q: Double = 0.5) -> Double {
            let sorted = samples.map { $0[keyPath:key] }.sorted()
            return sorted[Int(ceil(Double(sorted.count)*q))-1]
        }
        let delta = base.flatMap { start in peak.map { String(format:"%+.1f MiB",$0-start) } } ?? "?"
        return String(format:"p50 %.2f / p95 %.2f ms\nIN %.2f · RUN %.2f · OUT %.2f ms\nPSNR %.1f dB",
                      p(\.total),p(\.total,0.95),p(\.input),p(\.compute),p(\.output),try quality())
            + "\nRAM Δ " + delta
    }

    func spatial() throws -> String {
        let base = footprint()
        guard MTLFXSpatialScalerDescriptor.supportsDevice(device) else { throw ProbeError("MetalFX unavailable") }
        let desc = MTLFXSpatialScalerDescriptor()
        desc.inputWidth = source.width
        desc.inputHeight = source.height
        desc.outputWidth = output.width
        desc.outputHeight = output.height
        desc.colorTextureFormat = source.pixelFormat
        desc.outputTextureFormat = output.pixelFormat
        desc.colorProcessingMode = .perceptual
        let scaler = try need(desc.makeSpatialScaler(device: device))
        scaler.colorTexture = source
        scaler.outputTexture = output
        return try measure(base: base) {
            let t = nowMS()
            try gpu { scaler.encode(commandBuffer: $0) }
            let ms = nowMS()-t
            return Sample(total: ms,input: 0,compute: ms,output: 0)
        }
    }

    func ml(_ url: URL, _ config: MLModelConfiguration) throws -> String {
        let base = footprint()
        let model = try MLModel(contentsOf: url, configuration: config)
        let input = try Surface(cache,source.width,source.height)
        let target = try Surface(cache,output.width,output.height)
        let options = MLPredictionOptions()
        options.outputBackings = ["high": target.pixel]
        let features = try MLDictionaryFeatureProvider(dictionary: ["low":MLFeatureValue(pixelBuffer:input.pixel)])
        return try measure(base: base) {
            let start = nowMS()
            try copy(source,input.texture)
            let t = nowMS()
            let result = try model.prediction(from: features, options: options)
            let u = nowMS()
            let px = try need(result.featureValue(for:"high")?.imageBufferValue)
            guard CVPixelBufferGetWidth(px)==output.width, CVPixelBufferGetHeight(px)==output.height,
                  CVPixelBufferGetPixelFormatType(px)==kCVPixelFormatType_32BGRA else { throw ProbeError("Unexpected output") }
            var view: CVMetalTexture?
            CVMetalTextureCacheCreateTextureFromImage(nil,cache,px,nil,.bgra8Unorm,output.width,output.height,0,&view)
            let ref = try need(view)
            try withExtendedLifetime(ref) { try copy(need(CVMetalTextureGetTexture(ref)),output) }
            let end = nowMS()
            return Sample(total:end-start,input:t-start,compute:u-t,output:end-u)
        }
    }
}

enum MadeiraN2 {
    private static func plan(_ url: URL, _ config: MLModelConfiguration) async -> String {
        guard #available(iOS 17.4, *) else { return "Plan requires iOS 17.4" }
        do {
            let plan = try await MLComputePlan.load(contentsOf: url, configuration: config)
            guard case .neuralNetwork(let net) = plan.modelStructure else { return "Plan unavailable" }
            let names = net.layers.map { layer -> String in
                guard let usage = plan.deviceUsage(for: layer) else { return "?" }
                switch usage.preferred {
                case .neuralEngine: return "ANE"
                case .cpu: return "CPU"
                case .gpu: return "GPU"
                @unknown default: return "?"
                }
            }
            return "Plan only: " + names.joined(separator: " / ")
        } catch { return "Plan unavailable" }
    }

    private static func heat() -> String {
        switch ProcessInfo.processInfo.thermalState {
        case .nominal: return "nominal"
        case .fair: return "fair"
        case .serious: return "serious"
        case .critical: return "critical"
        @unknown default: return "?"
        }
    }

    private static func message(_ error: Error) -> String {
        if error is CancellationError { return "Stopped" }
        if let probe = error as? ProbeError { return probe.localizedDescription }
        let e = error as NSError
        return "\(e.domain) (\(e.code))"
    }

    static func run() async -> String {
        var lines = ["Madeira N2 v1 · 1152×800 → 2304×1600 · BGRA8",
                     "Thermal: " + heat() + " · 3 warm-ups + 30 samples"]
        do {
            try checkBudget()
            let probe = try Probe()
            do {
                let report = try autoreleasepool { try probe.spatial() }
                lines.append("MetalFX Spatial\n" + report)
            } catch { lines.append("MetalFX: " + message(error)) }
            try checkBudget()
            let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            defer { try? FileManager.default.removeItem(at: dir) }
            let src = dir.appendingPathComponent("N2.mlmodel")
            try need(Data(base64Encoded: madeiraN2Model,options: .ignoreUnknownCharacters)).write(to:src)
            let url = try await MLModel.compileModel(at:src)
            defer { try? FileManager.default.removeItem(at:url) }
            for units in [MLComputeUnits.cpuAndNeuralEngine, .cpuOnly] {
                try checkBudget()
                let config = MLModelConfiguration()
                config.computeUnits = units
                let label = units == .cpuOnly ? "Core ML CPU" : "Core ML CPU + ANE allowed"
                lines.append(label + "\n" + (await plan(url,config)))
                try checkBudget()
                do {
                    let report = try autoreleasepool { try probe.ml(url,config) }
                    lines.append(report)
                } catch { lines.append(message(error)) }
                CVMetalTextureCacheFlush(probe.cache,0)
            }
        } catch { lines.append(message(error)) }
        lines.append("End: " + heat())
        return lines.joined(separator:"\n\n")
    }
}
