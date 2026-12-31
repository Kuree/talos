// RUN: talos -O0 %s -o %t.o0 && %t.o0 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk --converge-limit=12000 | FileCheck %s

// IEEE 1800-2023 4.7, 9.2.2.2.1, 9.4.2: declaration order of always_comb
// blocks and reads of sibling elements in the same container must not prevent
// a pulse cycle from settling.
module top;
  bit en;

  // Forward order: first block reads its own sibling element a1[1].
  bit [7:0] a1[$] = {0, 7}, b1[$] = {0, 9}, k1[$] = {9}, x1, y1, z1;
  always_comb begin
    a1[0] = 2; if (en) a1[0] = 11;
    x1 = a1[1]; z1 = b1[0];
  end
  always_comb begin
    b1[0] = 4; if (en && a1[0] != 0) b1[0] = 13;
    y1 = k1[0];
  end

  // Reverse order: b2 declared before a2.
  bit [7:0] a2[$] = {0, 7}, b2[$] = {0, 9}, k2[$] = {9}, x2, y2, z2;
  always_comb begin
    b2[0] = 4; if (en && a2[0] != 0) b2[0] = 13;
    y2 = k2[0];
  end
  always_comb begin
    a2[0] = 2; if (en) a2[0] = 11;
    x2 = a2[1]; z2 = b2[0];
  end

  // Both peers read sibling elements on the containers they write.
  bit [7:0] a3[$] = {0, 7}, b3[$] = {0, 9}, x3, y3, z3;
  always_comb begin
    a3[0] = 2; if (en) a3[0] = 11;
    x3 = a3[1]; z3 = b3[0];
  end
  always_comb begin
    b3[0] = 4; if (en && a3[0] != 0) b3[0] = 13;
    y3 = b3[1];
  end

  // Reversed hub: both leaves declared before the central hub.
  bit [7:0] hb[$] = {0}, hc[$] = {0}, ha[$] = {0}, hab, hac, hba, hca;
  always_comb begin hb[0] = 4; if (en) hb[0] = 13; hba = ha[0]; end
  always_comb begin hc[0] = 6; if (en) hc[0] = 15; hca = ha[0]; end
  always_comb begin ha[0] = 2; if (en) ha[0] = 11; hab = hb[0]; hac = hc[0]; end

  initial begin
    #1 en = 1;
    #1 $display("fwd=%0d %0d %0d %0d %0d", a1[0], b1[0], z1, x1, y1);
       $display("rev=%0d %0d %0d %0d %0d", a2[0], b2[0], z2, x2, y2);
       $display("sib=%0d %0d %0d %0d %0d", a3[0], b3[0], z3, x3, y3);
       $display("hub=%0d %0d %0d:%0d %0d %0d %0d", ha[0], hb[0], hc[0], hab, hac, hba, hca);
    en = 0;
    #1 $display("fwd0=%0d %0d %0d %0d %0d", a1[0], b1[0], z1, x1, y1);
       $display("rev0=%0d %0d %0d %0d %0d", a2[0], b2[0], z2, x2, y2);
       $display("sib0=%0d %0d %0d %0d %0d", a3[0], b3[0], z3, x3, y3);
       $display("hub0=%0d %0d %0d:%0d %0d %0d %0d", ha[0], hb[0], hc[0], hab, hac, hba, hca);
    $finish(0);
  end

  // CHECK: fwd=11 13 13 7 9
  // CHECK-NEXT: rev=11 13 13 7 9
  // CHECK-NEXT: sib=11 13 13 7 9
  // CHECK-NEXT: hub=11 13 15:13 15 11 11
  // CHECK-NEXT: fwd0=2 4 4 7 9
  // CHECK-NEXT: rev0=2 4 4 7 9
  // CHECK-NEXT: sib0=2 4 4 7 9
  // CHECK-NEXT: hub0=2 4 6:4 6 2 2
endmodule
