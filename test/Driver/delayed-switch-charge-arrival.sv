// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=TWOSTATE
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A delayed non-trireg net connected to a trireg through a switch shows the
// trireg's charge only after its own propagation delay has elapsed, and retains
// its delivered charge strength until a subsequent change arrives (IEEE
// 1800-2023 6.6.4, 28.7, 28.8, 28.16).

`timescale 1ns/1ns
module top;
  // 1. Unidirectional switch onto delayed wire.
  trireg (small) c1;
  wire #5 n1;
  bit on = 0;
  nmos (n1, c1, on);

  // 2. Startup bidirectional switch onto delayed wire with downstream wire.
  trireg (small) c2;
  wire #5 n2;
  wire m2;
  tran (n2, c2);
  tran (n2, m2);

  // 3. Charged trireg decays after delayed wire already took its 1.
  trireg (small) #(0, 0, 8) c3;
  wire #5 n3;
  bit en3 = 1;
  bufif1 (c3, 1'b1, en3);
  tran (n3, c3);

  initial begin
    #2 $display("t2 n1=%b/%v n2=%b/%v m2=%b/%v", n1, n1, n2, n2, m2, m2);
    #3 on = 1;
    #1 en3 = 0;
    #1 $display("t7 n1=%b/%v n2=%b/%v m2=%b/%v", n1, n1, n2, n2, m2, m2);
    #5 $display("t12 n1=%b/%v c3=%b/%v n3=%b/%v", n1, n1, c3, c3, n3, n3);
    // c3 decays at t=14 (6+8); n3 receives c3's x at t=19 (14+5).
    #2 on = 0;
    #2 $display("t16 n1=%b/%v c3=%b/%v n3=%b/%v", n1, n1, c3, c3, n3, n3);
    #5 $display("t21 n1=%b/%v n3=%b/%v", n1, n1, n3, n3);
  end
endmodule

// CHECK:      t2 n1=z/HiZ n2=z/HiZ m2=z/HiZ
// CHECK-NEXT: t7 n1=z/HiZ n2=x/SmX m2=x/SmX
// CHECK-NEXT: t12 n1=x/SmX c3=1/Sm1 n3=1/Sm1
// CHECK-NEXT: t16 n1=x/SmX c3=x/SmX n3=1/Sm1
// CHECK-NEXT: t21 n1=z/HiZ n3=x/SmX

// TWOSTATE:      t2 n1=0/HiZ n2=0/HiZ m2=0/HiZ
// TWOSTATE-NEXT: t7 n1=0/HiZ n2=0/Sm0 m2=0/Sm0
// TWOSTATE-NEXT: t12 n1=0/Sm0 c3=1/Sm1 n3=1/Sm1
// TWOSTATE-NEXT: t16 n1=0/Sm0 c3=0/Sm0 n3=1/Sm1
// TWOSTATE-NEXT: t21 n1=0/HiZ n3=0/Sm0
