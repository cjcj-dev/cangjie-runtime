// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.env.getTempDirectory
import std.fs.*
import std.collection.ArrayList

main(): Int64 {
    let dir = Directory.createTemp(getTempDirectory())
    try {
        let paths = ArrayList<Path>()
        for (i in 0..128) {
            try (file = File.createTemp(dir)) {
                file.write(i.toString().toArray())
                paths.add(file.info.path)
            }
        }
        for (i in 0..paths.size) {
            if (String.fromUtf8(File.readFrom(paths[i])) != i.toString()) { return 1 }
        }
    } finally {
        remove(dir, recursive: true)
    }
    return 0
}
