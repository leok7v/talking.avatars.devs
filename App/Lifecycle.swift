import Foundation
import os

private let backgroundedLock = OSAllocatedUnfairLock(initialState: false)

var backgrounded: Bool {
    get { backgroundedLock.withLock { state in state } }
    set { backgroundedLock.withLock { state in state = newValue } }
}

func pauseWhileBackgrounded() {
    while backgrounded { Thread.sleep(forTimeInterval: 0.1) }
}
