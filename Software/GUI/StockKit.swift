// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Darwin

struct StockControl: Identifiable {
    enum Kind {
        case range(ClosedRange<Int>), menu([String]), target(Int), lfoTarget(Int)
    }
    let id: Int
    let group: Int
    let label: String
    let kind: Kind

    init(_ id: Int, _ group: Int, _ label: String, _ kind: Kind) {
        self.id = id
        self.group = group
        self.label = label
        self.kind = kind
    }
    func choices(in kit: StockKit) -> [(Int, String)] {
        let voice: Int
        switch kind {
        case .range: return []
        case .menu(let names): return names.enumerated().map { ($0.offset, $0.element) }
        case .target(let index): voice = index
        case .lfoTarget(let address): voice = kit.value(address) - 1
        }
        guard StockKit.targetRanges.indices.contains(voice) else { return [(0, "Off")] }
        return [(0, "Off")] + StockKit.targetRanges[voice].map { ($0, StockKit.targets[$0]) }
    }
}

struct StockKit {
    struct Failure: LocalizedError {
        let reason: String
        var errorDescription: String? { reason }
        init(_ reason: String) { self.reason = reason }
    }
    static let fullSize = 309 // eight name bytes followed by 301 stock parameters
    private(set) var data: Data
    init(_ data: Data) throws {
        guard [255, 272, Self.fullSize].contains(data.count) else {
            throw Failure("Expected an original Eurorack SND (255, 272 or 309 bytes). The file has \(data.count) bytes.")
        }
        self.data = data
    }
    var name: String { String(decoding: data.prefix(8).prefix { $0 != 0 }, as: UTF8.self) }
    mutating func rename(_ name: String) {
        let bytes = Array(name.utf8)
        guard (1...8).contains(bytes.count), bytes.allSatisfy({ (32...126).contains($0) }) else { return }
        data.replaceSubrange(0..<8, with: bytes + Array(repeating: 0, count: 8 - bytes.count))
    }
    func value(_ id: Int) -> Int { id + 8 < data.count ? Int(data[id + 8]) : 0 }
    mutating func set(_ control: StockControl, _ value: Int) {
        if case .range(let range) = control.kind {
            guard range.contains(value) else { return }
        } else {
            guard control.choices(in: self).contains(where: { $0.0 == value }) else { return }
        }
        guard self.value(control.id) != value else { return }
        if control.id + 8 >= data.count { data.append(Data(count: Self.fullSize - data.count)) }
        if (161...166).contains(control.id) { // PAR_VOICE_LFO1...6, followed by PAR_TARGET_LFO1...6
            let destination = control.id + 6
            let old = self.value(destination)
            let gap = StockKit.targetRanges.contains { $0.contains(old) } ? getModTargetGapIndex(UInt8(old)) : 255
            data[8 + destination] = getModTargetIdxFromGapIdx(UInt8(value - 1), gap)
        }
        data[8 + control.id] = UInt8(value)
    }
    func saveCopy(to url: URL) throws {
        try data.write(to: url, options: .withoutOverwriting)
    }
}

// Only files created by Save As in this editing session become writable targets.
struct StockSaveDestination {
    let url: URL
    private(set) var saved: Data

    static func withDirectoryLock<T>(_ directory: URL, _ body: () throws -> T) throws -> T {
        let fd = open(directory.path, O_RDONLY | O_DIRECTORY)
        guard fd >= 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        defer { close(fd) }
        // Coordinate editors on the directory. Atomic replacement changes the file's inode.
        guard flock(fd, LOCK_EX) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        defer { flock(fd, LOCK_UN) }
        return try body()
    }

    mutating func update(with kit: StockKit) throws {
        try Self.withDirectoryLock(url.deletingLastPathComponent()) {
            let attributes = try FileManager.default.attributesOfItem(atPath: url.path)
            guard url.resolvingSymlinksInPath().standardizedFileURL == url.standardizedFileURL,
                  attributes[.type] as? FileAttributeType == .typeRegular,
                  try Data(contentsOf: url) == saved else {
                throw StockKit.Failure("The saved kit changed outside the editor. Choose Save As to keep both versions.")
            }
            try kit.data.write(to: url, options: .atomic)
        }
        saved = kit.data
    }
}
