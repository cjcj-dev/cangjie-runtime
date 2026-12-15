// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Metadata table boundaries and static runtime text bounds on Darwin/iOS are
// synthesized directly by the linker via section$start$/section$end$ symbols
// in Cjstart.S and StackManager.cpp, eliminating the _dyld_image_count()
// startup scan. This empty translation unit remains only so legacy build
// scripts that still link section.o keep working cleanly.
