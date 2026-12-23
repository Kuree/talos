// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-watched-split.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +force > %t.out 2> %t.diag && FileCheck %s --check-prefix=FORCE < %t.out && FileCheck %s --check-prefix=FORCE-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +transport > %t.out 2> %t.diag && FileCheck %s --check-prefix=TRANSPORT < %t.out && FileCheck %s --check-prefix=TRANSPORT-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +next > %t.out 2> %t.diag && FileCheck %s --check-prefix=SLOT < %t.out && FileCheck %s --check-prefix=SLOT-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +overlap > %t.out 2> %t.diag && FileCheck %s --check-prefix=OVERLAP < %t.out && FileCheck %s --check-prefix=OVERLAP-SPLIT < %t.diag

// Writes of a watched object that do separate the state image of the runtime
// from the one generated code uses, for good or until a later slot, and still
// report every change. The bytecode twin checks the same sequences.

// A force takes an image of its own; the plain write before it does not.
// FORCE: 0 p=0
// FORCE-NEXT: 0 p.hi=0
// FORCE-NEXT: 0 p.lo=0
// FORCE-NEXT: 0 in=0
// FORCE-NEXT: 0 q=0
// FORCE-NEXT: 7 in=10
// FORCE-NEXT: 15 q=10
// FORCE-NEXT: 17 in=20
// FORCE-NEXT: 25 q=20
// FORCE-NEXT: 27 in=30
// FORCE-NEXT: 35 q=30
// FORCE-NEXT: done 30
// FORCE-SPLIT-NOT: talos-vpi-sharing
// FORCE-SPLIT: talos-vpi-sharing-revoked time=17 shared-before=1
// FORCE-SPLIT-NOT: talos-vpi-sharing

// A write scheduled for later takes one until it has landed. The second one
// removes the first, which is due after it (38.34, lrm-2023.txt:73560-73561).
// TRANSPORT: 0 p=0
// TRANSPORT-NEXT: 0 p.hi=0
// TRANSPORT-NEXT: 0 p.lo=0
// TRANSPORT-NEXT: 0 in=0
// TRANSPORT-NEXT: 0 q=0
// TRANSPORT-NEXT: 7 in=10
// TRANSPORT-NEXT: 15 q=10
// TRANSPORT-NEXT: 20 in=30
// TRANSPORT-NEXT: 25 q=30
// TRANSPORT-NEXT: done 30
// TRANSPORT-SPLIT-NOT: talos-vpi-sharing
// TRANSPORT-SPLIT: talos-vpi-sharing-rejoined time=20
// TRANSPORT-SPLIT-NOT: talos-vpi-sharing

// A pending cbNextSimTime callback observes the running slot on an image of
// the runtime. The callback itself runs after that, so its write already finds
// the images joined.
// SLOT: 0 p=0
// SLOT-NEXT: 0 p.hi=0
// SLOT-NEXT: 0 p.lo=0
// SLOT-NEXT: 0 in=0
// SLOT-NEXT: 0 q=0
// SLOT-NEXT: 10 in=40
// SLOT-NEXT: 15 q=40
// SLOT-NEXT: 17 in=10
// SLOT-NEXT: 20 in=40
// SLOT-NEXT: done 40
// SLOT-SPLIT-NOT: talos-vpi-sharing
// SLOT-SPLIT: talos-vpi-sharing-rejoined time=10
// SLOT-SPLIT-NEXT: talos-vpi-sharing-rejoined time=20
// SLOT-SPLIT-NOT: talos-vpi-sharing

// A member and its parent are two watched objects over the same bits.
// OVERLAP: 0 p=0
// OVERLAP-NEXT: 0 p.hi=0
// OVERLAP-NEXT: 0 p.lo=0
// OVERLAP-NEXT: 0 in=0
// OVERLAP-NEXT: 0 q=0
// OVERLAP-NEXT: 7 p=3
// OVERLAP-NEXT: 7 p.lo=3
// OVERLAP-NEXT: 15 q=3
// OVERLAP-NEXT: 17 p=81
// OVERLAP-NEXT: 17 p.hi=5
// OVERLAP-NEXT: 17 p.lo=1
// OVERLAP-NEXT: 25 q=81
// OVERLAP-NEXT: done 81
// OVERLAP-SPLIT-NOT: talos-vpi-sharing
// OVERLAP-SPLIT: talos-vpi-sharing-revoked time=7 shared-before=1
// OVERLAP-SPLIT-NOT: talos-vpi-sharing

module top;
  timeunit 1ns; timeprecision 1ns;
  typedef struct packed { logic [3:0] hi, lo; } pair_t;
  bit clk;
  pair_t p = 0;
  logic [7:0] in = 0, q = 0;
  always #5 clk = !clk;
  always @(posedge clk) q <= in + p;
  initial #42 $finish;
  final $display("done %0d", q);
endmodule
