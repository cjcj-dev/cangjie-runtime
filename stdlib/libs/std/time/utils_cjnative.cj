/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This file defines cjnative utils functions of time class.
 */

package std.time

/**
 * Implemented in runtime, it returns seconds, nanoseconds.
 *
 * @return a instance representing a native clock.
 *
 * @since 0.18.4
 */
@FastNative
foreign func CJ_TIME_Now(): NativeClock

@FastNative
foreign func CJ_TIME_MonotonicNow(): NativeClock

/**
 * Reads the real-time clock. Use monoNow() for the monotonic clock.
 *
 * @return a tuple containing seconds since the Unix epoch, nanoseconds within the second.
 *
 * @since 0.18.4
 */
@Frozen
func systemNow(): (Int64, Int64) {
    let nc = unsafe { CJ_TIME_Now() }
    if (nc.nanosec < 0) {
        throw IllegalStateException("Failed to read the real-time clock.")
    }
    return (nc.sec, nc.nanosec)
}

func monoNow(): (Int64, Int64) {
    let nc = unsafe { CJ_TIME_MonotonicNow() }
    if (nc.nanosec < 0) {
        throw IllegalStateException("Failed to read the monotonic clock.")
    }
    return (nc.sec, nc.nanosec)
}
