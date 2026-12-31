// RUN: talos -O3 --two-state %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// With two states the charge of a trireg decays to 0, the value of x, once and
// not again and again: the simulation ends when nothing else happens (IEEE
// 1800-2023 28.16.2).
module top;
  logic v = 1, en = 1;
  wire near, other;
  trireg #(1, 2, 3) charge, idle;
  bufif1 (charge, v, en);
  tran (near, charge);
  tran (other, idle);

  initial begin
    #5 en = 0;
    #2 $display("%b %b %b", charge, near, other);
    #3 $display("%b %b %b", charge, near, other);
  end
  final $display("end at %0t", $time);
endmodule

// CHECK:      1 1 0
// CHECK-NEXT: 0 0 0
// CHECK-NEXT: end at 10
