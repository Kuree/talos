// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-watched-rejoin.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +step > %t.out 2> %t.diag && FileCheck %s --check-prefix=STEP < %t.out && FileCheck %s --check-prefix=JOINED < %t.diag
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +sync > %t.out 2> %t.diag && FileCheck %s --check-prefix=SYNC < %t.out && FileCheck %s --check-prefix=SAME-SLOT < %t.diag
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +nba > %t.out 2> %t.diag && FileCheck %s --check-prefix=SYNC < %t.out && FileCheck %s --check-prefix=APART < %t.diag
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +anew > %t.out 2> %t.diag && FileCheck %s --check-prefix=SYNC < %t.out && FileCheck %s --check-prefix=SHARED --allow-empty < %t.diag
// RUN: talos -O1 --vpi=full --native-scheduler=eval --two-state %s %t.so -o %t
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +step > %t.out 2> %t.diag && FileCheck %s --check-prefix=STEP < %t.out && FileCheck %s --check-prefix=JOINED < %t.diag

// A cbNextSimTime callback registered at each edge of a watched clock gives the
// runtime a state image of its own until the next slot, and a cbNBASynch
// callback until it has run. Writes made meanwhile, or later in the slot, do
// not keep it: it joins the image of generated code again.
// STEP: 15 q=111
// STEP-NEXT: 25 q=122
// STEP-NEXT: 35 q=133
// STEP-NEXT: done 133

// SYNC: 0 q=0
// SYNC-NEXT: 15 q=11
// SYNC-NEXT: 25 q=22
// SYNC-NEXT: 35 q=33
// SYNC-NEXT: done 33

// JOINED-NOT: talos-vpi-sharing-revoked
// JOINED: talos-vpi-sharing-rejoined time=10
// JOINED-NOT: talos-vpi-sharing-revoked
// JOINED: talos-vpi-sharing-rejoined time=20
// JOINED-NOT: talos-vpi-sharing-revoked
// JOINED: talos-vpi-sharing-rejoined time=30
// JOINED-NOT: talos-vpi-sharing-revoked

// SAME-SLOT-NOT: talos-vpi-sharing-revoked
// SAME-SLOT: talos-vpi-sharing-rejoined time=5
// SAME-SLOT-NOT: talos-vpi-sharing-revoked
// SAME-SLOT: talos-vpi-sharing-rejoined time=15
// SAME-SLOT-NOT: talos-vpi-sharing-revoked

// A write from cbNBASynch comes between evaluation and the NBA updates that
// it staged, so it separates the images for good.
// APART: talos-vpi-sharing-rejoined time=5
// APART: talos-vpi-sharing-revoked time=15 shared-before=0
// APART-NOT: talos-vpi-sharing-rejoined

// A callback on the clock that each edge registers anew leaves nothing on its
// way at the end of the slot, so the writes there do not separate the images.
// SHARED-NOT: talos-vpi-sharing

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] a = 0, b = 0, q = 0;
  always #5 clk = !clk;
  always @(posedge clk) q <= a + b;
  initial #42 $finish;
  final $display("done %0d", q);
endmodule
