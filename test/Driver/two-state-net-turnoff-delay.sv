// RUN: talos -O3 %s -o %t.four && %t.four | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.fourbc && %t.fourbc | FileCheck %s --check-prefix=FOUR
// RUN: talos -O0 --two-state %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --vpi=full %s -o %t.full && %t.full | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s --check-prefix=TWO

// A delayed net under --two-state selects its turn-off delay from the resolved
// four-state transition to Z before converting Z to 0, both when the published
// logic bit changes (1 -> Z) and when only strength changes (0 -> Z) (IEEE
// 1800-2023 21.2.1.4, 28.16 Table 28-9).

`timescale 1ns/1ns
module top;
  bit en = 1;
  wire #(5, 3, 9) a, b;
  bufif1 (a, 1'b1, en);
  bufif1 (weak0, weak1) (b, 1'b0, en);

  initial begin
    #8 $monitor("%0d %v %v %b%b", $time, a, b, a, b);
    #2 en = 0;
    #5 en = 1; // 5-tick off pulse rejected by 9-tick turn-off delay
    #5 en = 0;
    #14 en = 1;
    #10;
  end

  initial #8 forever @(a) $display("event %0d %b", $time, a);
endmodule

// FOUR:      8 St1 We0 10
// FOUR-NEXT: event 29 z
// FOUR-NEXT: 29 HiZ HiZ zz
// FOUR-NEXT: 37 HiZ We0 z0
// FOUR-NEXT: event 39 1
// FOUR-NEXT: 39 St1 We0 10

// TWO:       8 St1 We0 10
// TWO-NEXT:  event 29 0
// TWO-NEXT:  29 HiZ HiZ 00
// TWO-NEXT:  37 HiZ We0 00
// TWO-NEXT:  event 39 1
// TWO-NEXT:  39 St1 We0 10
