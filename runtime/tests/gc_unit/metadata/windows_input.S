// Synthetic compiler metadata input, not a copy of an unwind implementation.
.text
.p2align 4
.globl MetadataNoDescriptor
.seh_proc MetadataNoDescriptor
MetadataNoDescriptor:
.seh_endprologue
nop
nop
ret
.seh_endproc
.p2align 4
.globl MetadataNoMap
.seh_proc MetadataNoMap
MetadataNoMap:
.seh_endprologue
nop
nop
ret
.seh_endproc
.p2align 4
.globl MetadataPresent
.seh_proc MetadataPresent
MetadataPresent:
.seh_endprologue
nop
nop
ret
.seh_endproc
.data
.p2align 3
.globl MetadataNoMapDesc
MetadataNoMapDesc:
.long 0
.long 3
.zero 24
.globl MetadataPresentDesc
MetadataPresentDesc:
.long .Lmap - MetadataPresentDesc
.long 3
.zero 24
.p2align 3
.Lmap:
.zero 64

.section .cjfuncmap3$m,"dr"
.p2align 3
.globl MetadataPresentRecord
MetadataPresentRecord:
.long MetadataPresent - MetadataPresentRecord
.long MetadataPresentDesc - MetadataPresentRecord
