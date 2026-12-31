// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.argopt.*
import std.unittest.*

@Test
class ArgOptExamples {
    @TestCase
    func shortFlagsAndValues(): Unit {
        let opts = ArgOpt(["-a", "-b", "-cbar", "-d", "baz"], "abc:d:", [])
        @Assert(opts.getArg("a"), Some(""))
        @Assert(opts.getArg("b"), Some(""))
        @Assert(opts.getArg("c"), Some("bar"))
        @Assert(opts.getArg("d"), Some("baz"))
    }

    @TestCase
    func longFlagsAndValues(): Unit {
        let specs = ["testA=", "testB"]
        let opts = ArgOpt(["--testA=foo", "--testB"], "", specs)
        @Assert(opts.getArg("testA"), Some("foo"))
        @Assert(opts.getArg("testB"), Some(""))
        let detached = ArgOpt(["--testA", "--testB"], "", specs)
        @Assert(detached.getArg("testA"), Some("--testB"))
        @Assert(detached.getArg("testB").isNone())
    }
}
