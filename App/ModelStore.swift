import Foundation
import Combine

final class ModelStore: NSObject, ObservableObject,
                        URLSessionDownloadDelegate {

    private struct ModelSpec {
        let url: URL
        let fileName: String
        let expectedSize: Int
        let label: String
    }

    private static let spec: ModelSpec = {
        func make(_ name: String, _ size: Int) -> ModelSpec {
            ModelSpec(
                url: URL(string:
                    "https://huggingface.co/leok7v/\(name)/resolve/main/" +
                    "\(name)_I2_S.gguf")!,
                fileName: "\(name)_I2_S.gguf",
                expectedSize: size,
                label: name)
        }
        var chosen = make("Falcon-E-3B", 999_908_608)
        if platformWantsSmallBrain {
            chosen = make("Falcon-E-1B", 666_324_256)
        }
        return chosen
    }()

    static var remoteURL: URL  { spec.url }
    static var fileName: String { spec.fileName }
    static var expectedSize: Int { spec.expectedSize }
    static var modelLabel: String { spec.label }

    @Published var isPresent = false
    @Published var isDownloading = false
    @Published var progress: Double = 0 // 0..1
    @Published var errorText: String?

    var onReady: ((URL) -> Void)?

    private var session: URLSession?
    private var task: URLSessionDownloadTask?

    static var modelsDir: URL {
        let base = FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return base.appendingPathComponent("Models", isDirectory: true)
    }

    static var modelURL: URL {
        modelsDir.appendingPathComponent(fileName)
    }

    override init() {
        super.init()
        refreshPresence()
    }

    func presentOnDisk() -> Bool {
        let size = (try? Self.modelURL.resourceValues(
            forKeys: [.fileSizeKey]).fileSize) ?? 0
        return size == Self.expectedSize
    }

    func refreshPresence() { isPresent = presentOnDisk() }   // main thread

    func startDownload() {
        if !Thread.isMainThread {
            DispatchQueue.main.async { self.startDownload() }
        } else if !isDownloading, !isPresent {
            try? FileManager.default.createDirectory(
                at: Self.modelsDir, withIntermediateDirectories: true)
            let cfg = URLSessionConfiguration.default
            cfg.allowsCellularAccess = true
            cfg.waitsForConnectivity = true
            let s = URLSession(configuration: cfg, delegate: self,
                               delegateQueue: nil)
            session = s
            isDownloading = true
            progress = 0
            errorText = nil
            let t = s.downloadTask(with: Self.remoteURL)
            task = t
            t.resume()
        }
    }

    func cancel() {
        task?.cancel()
        task = nil
        isDownloading = false
    }

    func urlSession(_ session: URLSession,
                    downloadTask: URLSessionDownloadTask,
                    didWriteData bytesWritten: Int64,
                    totalBytesWritten: Int64,
                    totalBytesExpectedToWrite: Int64) {
        if totalBytesExpectedToWrite > 0 {
            let p = Double(totalBytesWritten)
                  / Double(totalBytesExpectedToWrite)
            DispatchQueue.main.async { self.progress = p }
        }
    }

    func urlSession(_ session: URLSession,
                    downloadTask: URLSessionDownloadTask,
                    didFinishDownloadingTo location: URL) {
        // Validate it's a real payload, not an HTML error page.
        let ok = (downloadTask.response as? HTTPURLResponse)?
            .statusCode == 200
        let dst = Self.modelURL
        do {
            if ok {
                try? FileManager.default.removeItem(at: dst)
                try FileManager.default.moveItem(at: location, to: dst)
                let size = (try? dst.resourceValues(
                    forKeys: [.fileSizeKey]).fileSize) ?? 0
                if size == Self.expectedSize {
                    var u = dst
                    var values = URLResourceValues()
                    values.isExcludedFromBackup = true
                    try? u.setResourceValues(values)
                    DispatchQueue.main.async {
                        self.isDownloading = false
                        self.progress = 1
                        self.isPresent = true
                        self.onReady?(dst)
                    }
                } else {
                    try? FileManager.default.removeItem(at: dst)
                    throw URLError(.cannotDecodeContentData)
                }
            } else {
                throw URLError(.badServerResponse)
            }
        } catch {
            DispatchQueue.main.async {
                self.isDownloading = false
                self.errorText = "save failed: \(error.localizedDescription)"
            }
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask,
                    didCompleteWithError error: Error?) {
        if let error {
            DispatchQueue.main.async {
                self.isDownloading = false
                self.errorText = error.localizedDescription
            }
        }
    }

}
