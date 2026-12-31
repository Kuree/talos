// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The image used to compare the whole struct preserves the unknown plane
// and changes of any member (IEEE 1800-2023 21.2.3).
module top;
  typedef struct { bit flag; logic datum; } record_t;
  record_t r;
  initial begin
    r.datum = 0;
    $monitor("%p", r);
    #1 r.flag = 1;
    #1 r.datum = 'x;
    #1 r.datum = 'z;
    #1 r.datum = 0;
    r.datum = 'z;
    #1 $finish(0);
  end
endmodule

// IR: simulation.aggregate.bits
// CHECK: '{flag:0, datum:0}
// CHECK-NEXT: '{flag:1, datum:0}
// CHECK-NEXT: '{flag:1, datum:x}
// CHECK-NEXT: '{flag:1, datum:z}
// CHECK-NOT: flag
