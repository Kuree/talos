// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The queue still has its Preponed contents when the event is triggered.
// Its index uses the trigger and time of this step (15.5.3, 16.5.1).
module top;
  int q[$] = '{7, 8};
  event e;
  initial begin
    #1 $monitor("%0d %0d %0d", $time, $sampled(q[e.triggered]),
                $sampled(q[$time % 2]));
    #1 q[1] = 9;
    -> e;
    #1;
    #1 -> e;
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK:      1 7 8
// CHECK-NEXT: 2 8 7
// CHECK-NEXT: 3 7 9
// CHECK-NEXT: 4 9 7
// CHECK-NEXT: 5 7 9
// CHECK-NOT:  {{.}}
