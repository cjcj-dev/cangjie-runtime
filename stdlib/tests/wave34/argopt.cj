/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.argopt

main(): Int64 {
    runCase("long option takes the next argument even if it starts with a dash") {
        let opts = ArgOpt(["--arg2", "--arg3=2"], "", ["arg2=", "arg3="])
        opts.getArg("arg2") == Some("--arg3=2") && opts.getArg("arg3").isNone() && opts.getUnparseArgs().isEmpty()
    }
    runCase("explicit dash-prefixed and detached ordinary values") {
        let opts = ArgOpt(["--name=-a", "--other", "é"], "a", ["name=", "other="])
        opts.getArg("name") == Some("-a") && opts.getArg("other") == Some("é")
    }
    runCase("non-ASCII short option") {
        let opts = ArgOpt(["-é", "-aé"], "a:", [])
        opts.getUnparseArgs() == ["-é"] && opts.getArg("a") == Some("é")
    }
    runCase("colon is short option metadata") {
        let opts = ArgOpt(["-:"], "a:", [])
        opts.getUnparseArgs() == ["-:"] && opts.getArgumentsMap().isEmpty()
    }
    failures
}
