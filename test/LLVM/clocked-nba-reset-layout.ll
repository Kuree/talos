; REQUIRES: llvm-pass-plugin
; RUN: %llvm_dist/bin/opt -load-pass-plugin=%pass_plugin -passes=talos-clocked-guard-layout -S %s | FileCheck %s
; Layout consumes bit positions and confidence from native allocation attributes.
; The object and predicate identifiers carry no hardware meaning.

target datalayout = "e-p:64:64"
@a = internal global [2 x i8] zeroinitializer, align 2 #1
@b = internal global [2 x i8] zeroinitializer, align 2 #2
@p = internal externally_initialized constant ptr @a, align 8 #3

; The normal state has bit 8 set in a and clear in b. Both loads include
; another byte whose contents remain unknown. Crossing the two independent
; hints takes the weaker confidence.
; CHECK-LABEL: define void @f(
; CHECK: br i1 %known, label %first, label %second, !prof ![[HOT:[0-9]+]]
; CHECK: br i1 %neighbor, label %left, label %right{{$}}
; CHECK: br i1 %pointerbit, label %x, label %y{{$}}
define void @f(ptr %out) #0 {
entry:
  %ptr = load ptr, ptr @p
  %v = load i16, ptr %ptr, align 2
  %u = load i16, ptr @b, align 2
  %vbit = and i16 %v, 256
  %ubit = and i16 %u, 256
  %ones = icmp ne i16 %vbit, 0
  %zero = icmp eq i16 %ubit, 0
  %known = and i1 %ones, %zero
  br i1 %known, label %first, label %second
first:
  store volatile i8 1, ptr %out
  br label %next
second:
  store volatile i8 2, ptr %out
  br label %next
next:
  %neighbor = trunc i16 %v to i1
  br i1 %neighbor, label %left, label %right
left:
  store volatile i8 3, ptr %out
  br label %check
right:
  store volatile i8 4, ptr %out
  br label %check
check:
  %pointerbytes = load i8, ptr @p
  %pointerbit = trunc i8 %pointerbytes to i1
  br i1 %pointerbit, label %x, label %y
x:
  store volatile i8 5, ptr %out
  br label %join
y:
  store volatile i8 6, ptr %out
  br label %join
join:
  store volatile i8 7, ptr %out
  br label %exit
exit:
  ret void
}

attributes #0 = { "schedule.clocked_kernel" }
attributes #1 = { "talos.nba.reset.bit.8"="16" }
attributes #2 = { "talos.nba.reset.bit.8"="-8" }
attributes #3 = { "talos.nba.reset.base.bit.8"="16" }
; CHECK: ![[HOT]] = !{!"branch_weights", i32 8, i32 1}
