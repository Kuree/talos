; REQUIRES: aarch64-registered-target
; RUN: %llvm_dist/bin/opt -passes='require<profile-summary>,function(codegenprepare)' -S %s | FileCheck %s
; RUN: %llvm_dist/bin/opt -disable-cgp-select2branch -passes='require<profile-summary>,function(codegenprepare)' -S %s | FileCheck %s --check-prefix=OPTION

; This test expects a bug in LLVM: stock CodeGenPrepare moves a load past a
; write to the same memory. If the test fails after an LLVM update, LLVM has
; probably fixed the bug: then remove the workaround as the comment at
; kNoSelectToBranchOption in tools/driver/TargetBackend.h says. The second run
; has the option of the workaround, with which every load stays.

target datalayout = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128-Fn32"
target triple = "aarch64-unknown-linux-gnu"

@state = internal global i256 1, align 16
@other = internal global i256 1, align 16

declare void @fill(ptr)
declare void @llvm.lifetime.start.p0(ptr)
declare void @llvm.lifetime.end.p0(ptr)

define void @publish() #0 {
  call void @fill(ptr @state)
  call void @fill(ptr @other)
  ret void
}

; CHECK-LABEL: define i256 @store_between(
; CHECK: store i256 7, ptr @state
; CHECK: select.true.sink:
; CHECK-NEXT: %old = load i256, ptr @state
define i256 @store_between(i64 %key, i256 %other) #0 {
  %old = load i256, ptr @state, align 16
  store i256 7, ptr @state, align 16
  %taken = icmp eq i64 %key, 0
  %value = select i1 %taken, i256 %old, i256 %other
  ret i256 %value
}

; CHECK-LABEL: define i130 @buffer_reused(
; CHECK: call void @fill(ptr %second)
; CHECK: select.false.sink:
; CHECK-NEXT: %old = load i130, ptr %first
define i130 @buffer_reused() #0 {
  %first = alloca i130, align 16
  %second = alloca i130, align 16
  call void @llvm.lifetime.start.p0(ptr %first)
  call void @fill(ptr %first)
  %old = load i130, ptr %first, align 16
  call void @llvm.lifetime.end.p0(ptr %first)
  call void @llvm.lifetime.start.p0(ptr %second)
  call void @fill(ptr %second)
  %unknown = load i130, ptr %second, align 16
  call void @llvm.lifetime.end.p0(ptr %second)
  %taken = icmp ne i130 %unknown, 0
  %value = select i1 %taken, i130 0, i130 %old
  ret i130 %value
}

; CHECK-LABEL: define i256 @group(
; CHECK: store i256 7, ptr @other
; CHECK: select.true.sink:
; CHECK-NEXT: %a = load i256, ptr @state
; CHECK: select.false.sink:
; CHECK-NEXT: %b = load i256, ptr @other
define i256 @group(i64 %key, i256 %x) #0 {
  %a = load i256, ptr @state, align 16
  %b = load i256, ptr @other, align 16
  store i256 7, ptr @state, align 16
  store i256 7, ptr @other, align 16
  %taken = icmp eq i64 %key, 0
  %first = select i1 %taken, i256 %a, i256 %x, !prof !0
  %second = select i1 %taken, i256 %x, i256 %b, !prof !0
  %sum = add i256 %first, %second
  ret i256 %sum
}

; CHECK-LABEL: define i256 @other_block(
; CHECK: call void @fill(ptr @state)
; CHECK: select.true.sink:
; CHECK-NEXT: %old = load i256, ptr @state
define i256 @other_block(i64 %key, i1 %write, i256 %other) #0 {
entry:
  %old = load i256, ptr @state, align 16
  br i1 %write, label %then, label %end
then:
  call void @fill(ptr @state)
  br label %end
end:
  %taken = icmp eq i64 %key, 0
  %value = select i1 %taken, i256 %old, i256 %other
  ret i256 %value
}

; CHECK-LABEL: define i256 @possible_alias(
; CHECK: store i64 7, ptr %target
; CHECK: select.true.sink:
; CHECK-NEXT: %old = load i256, ptr @state
define i256 @possible_alias(i64 %key, ptr %target, i256 %other) #0 {
  %old = load i256, ptr @state, align 16
  store i64 7, ptr %target, align 8
  %taken = icmp eq i64 %key, 0
  %value = select i1 %taken, i256 %old, i256 %other
  ret i256 %value
}

; The inner select moves into the branch of the outer one, and its load after it.
; CHECK-LABEL: define i256 @selected_twice(
; CHECK: store i256 7, ptr @state
; CHECK: select.false.sink:
; CHECK-NEXT: %old = load i256, ptr @state
define i256 @selected_twice(i32 %first, i32 %second, i256 %x, i256 %y) #0 {
  %old = load i256, ptr @state, align 16
  %is.first = icmp eq i32 %first, 1
  %mask = select i1 %is.first, i256 %x, i256 0
  %inner = select i1 %is.first, i256 %mask, i256 %old
  store i256 7, ptr @state, align 16
  %is.second = icmp eq i32 %second, 1
  %value = select i1 %is.second, i256 %inner, i256 %y
  ret i256 %value
}

; OPTION-NOT: select.true.sink
; OPTION-NOT: select.false.sink
; OPTION: attributes #0

attributes #0 = { nounwind "target-cpu"="cortex-x925" }

!0 = !{!"branch_weights", i32 1000000, i32 1}
