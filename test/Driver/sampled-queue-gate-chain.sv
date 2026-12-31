// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// VPI can write the inner gate. Both histories start at the declaration
// value even if the queue changes before the first tick (16.5.1).
module top;
  int q[$] = '{3};
  bit go = 1, c;
  function automatic int at(int i); return q[i]; endfunction
  always @(posedge c)
    for (int i = 0; i < 1; ++i)
      $display("%0d", $past($past(at(i), 1, go)));
  initial repeat (5) begin
    q[0]++;
    #1 c = 1;
    #1 c = 0;
  end
endmodule

// CHECK: 3
// CHECK-NEXT: 3
// CHECK-NEXT: 4
// CHECK-NEXT: 5
// CHECK-NEXT: 6
