// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.unittest.*

@Test
class Utf8Boundaries {
    @TestCase
    func rejectInvalidLeaders(): Unit {
        for (byte in [0xC0u8, 0xC1u8, 0xF5u8, 0xF6u8, 0xF7u8]) {
            @ExpectThrows[IllegalArgumentException](Rune.utf8Size([byte], 0))
        }
    }

    @TestCase
    func widthRequiresOnlyTheLeader(): Unit {
        @Assert(Rune.utf8Size([0xC2], 0), 2)
        @Assert(Rune.utf8Size([0xF4], 0), 4)
    }

    @TestCase
    func omittedStartIgnoresPayload(): Unit {
        let range = Range<Int64>(1, 2, 1, false, true, false)
        @Expect("abc"[range], "ab")
        @Expect("abc"[1..2], "b")
        // The unused start is a continuation byte in this closed range.
        @Expect("éx"[Range<Int64>(1, 1, 1, false, true, true)], "é")
    }
}

@When[local_mode_api == "on"]
@Test
func localSlicesIgnoreOmittedStart(): Unit {
    let range = Range<Int64>(1, 2, 1, false, true, false)
    let local: String @local! = String("abc") @local!
    let view: String @local? = local
    let localSize = local[range].size
    let viewSize = view[range].size
    @Expect(localSize, 2)
    @Expect(viewSize, 2)
}
