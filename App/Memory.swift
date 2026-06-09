import Foundation

enum Memory {
    static let MB: Int64 = 1024 * 1024
    static let GB: Int64 = 1024 * MB
    static let safetyBuffer: Int64 = 512 * MB

    static let ramTotal = Int64(ProcessInfo.processInfo.physicalMemory)

    private static func taskInfo<T>(_ flavor: Int32, _ info: inout T) -> Bool {
        var count = mach_msg_type_number_t(
            MemoryLayout<T>.size / MemoryLayout<integer_t>.size)
        let kr = withUnsafeMutablePointer(to: &info) { pointer in
            pointer.withMemoryRebound(
                to: integer_t.self, capacity: Int(count)) { rebound in
                task_info(mach_task_self_,
                          task_flavor_t(flavor), rebound, &count)
            }
        }
        return kr == KERN_SUCCESS
    }

    static func ramUsed() -> Int64 {
        var info = mach_task_basic_info()
        let ok = taskInfo(MACH_TASK_BASIC_INFO, &info)
        return ok ? Int64(info.resident_size) : 0
    }

    static func vmInfo() -> (footprint: Int64, remaining: Int64) {
        var info = task_vm_info_data_t()
        let ok = taskInfo(TASK_VM_INFO, &info)
        return ok
            ? (Int64(info.phys_footprint), Int64(info.limit_bytes_remaining))
            : (0, .max)
    }

    static func footprint() -> Int64 { vmInfo().footprint }

    static func available() -> Int64 { platformAvailableMemory() }

    static func isLow() -> Bool { available() < safetyBuffer }

    static func mb(_ bytes: Int64) -> String {
        String(format: "%.0f MB", Double(bytes) / Double(MB))
    }

    static func report() -> String {
        let vm = vmInfo()
        return "rss \(mb(ramUsed())) · footprint \(mb(vm.footprint)) · "
             + "budget \(mb(vm.remaining)) · total \(mb(ramTotal))"
    }

}

var lowMemoryWarning = 0
