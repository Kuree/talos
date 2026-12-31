// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A const ref and reads within a call use the prior tick. Two selected
// entries need two histories even when the array has 65 elements. The queue
// changes in place after the tick (16.5.1, 16.6, 16.9.3).
module top;
  bit c;
  int n, w[80:16] = '{default:3};
  int q[$] = '{2, 3};
  always #2 c = !c;
  always @(negedge c) begin
    n++;
    w[80]++;
    w[17] += 2;
    q[0]++;
  end

  function automatic int add(const ref int x, input int y);
    return x + y;
  endfunction
  function automatic int banks(int i);
    return w[80] + w[17] + i;
  endfunction
  function automatic int total(int i);
    return q.sum() + i;
  endfunction

  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d %0d", $past(add(n, i)), $past(banks(i)),
               $past(total(i)));
  initial #19 $finish(0);
endmodule

// CHECK:      0 6 5
// CHECK-NEXT: 0 6 5
// CHECK-NEXT: 1 9 6
// CHECK-NEXT: 2 12 7
// CHECK-NEXT: 3 15 8
