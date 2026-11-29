// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Force-include when compiling CjHeapData.cpp to exercise the POSIX branch
// used by SDKs without a search-only directory handle.
#include <fcntl.h>
#undef O_PATH
#undef O_SEARCH
