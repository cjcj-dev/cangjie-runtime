// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Calls the real CJ_MCC_StartLocalRegion stub from a frame laid out like a
// managed one. The mock resolver adds the distance a stack map would record.
#include <cstdint>
#include <cstdio>
extern "C" { void* seen; void* savedSlot; uint64_t MRT_GetThreadLocalData(){return 0;}
void MCC_StartLocalRegion(void* p){seen=p;}
void* MRT_GetStubCallerFrameAddress(uint64_t* stub){return (void*)(stub[0]+0xf80);}
void managed(); }
asm(R"(.globl managed
.seh_proc managed
managed: pushq %rbp
.seh_pushreg %rbp
movq %rsp, savedSlot(%rip)
subq $0x1000,%rsp
.seh_stackalloc 0x1000
leaq 0x80(%rsp),%rbp
.seh_setframe %rbp,0x80
.seh_endprologue
callq CJ_MCC_StartLocalRegion
addq $0x1000,%rsp
popq %rbp
retq
.seh_endproc
)");
int main(){managed();printf("%s owner=%p saved-rbp slot=%p delta=0x%llx\n",seen==savedSlot?"PASS":"FAIL",seen,savedSlot,(unsigned long long)((char*)savedSlot-(char*)seen));return seen!=savedSlot;}
