import Foundation

enum TraceLevel: Hashable {
    case debug, info, warn, error

    var c: trace_level {
        switch self {
            case .debug: return trace_level_debug
            case .info:  return trace_level_info
            case .warn:  return trace_level_warn
            case .error: return trace_level_error
        }
    }
}

func trace(_ level: TraceLevel = .info, _ message: String,
           file: StaticString = #fileID, function: StaticString = #function,
           line: Int = #line) {
    let f  = UnsafeRawPointer(file.utf8Start).assumingMemoryBound(to: CChar.self)
    let fn = UnsafeRawPointer(function.utf8Start).assumingMemoryBound(to: CChar.self)
    message.withCString { m in
        trace_emit(level.c, f, Int32(line), fn, m)
    }
}
