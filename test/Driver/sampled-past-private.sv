// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A call may change its own automatic arrays and a new object. Distinct
// labels and a default leave no unique case report (12.5.3, 13.4.2).
class box;
  int value;
  function new(int x);
    value = x;
  endfunction
  function int get();
    return value;
  endfunction
endclass

module top;
  bit c;
  int n;
  always #2 c = !c;
  always @(negedge c) n++;

  function automatic int count(int x);
    int a[2];
    a[0] = x;
    a[1] = 4;
    return a.find() with (item > 1).size();
  endfunction

  function automatic int sum(int x);
    int a[], q[$], total = 0;
    a = new[2];
    a[0] = x;
    q.push_back(a.sum());
    q.push_back(2);
    foreach (q[i]) total += q[i];
    return total;
  endfunction

  function automatic int boxed(int x);
    box b = new(x);
    b.value++;
    unique case (x)
      0, 1: return b.get();
      2: return 4;
      default: return b.get() + 1;
    endcase
  endfunction

  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d %0d", $past(count(n + i)), $past(sum(n + i)),
               $past(boxed(n + i)));
  initial #19 $finish(0);
endmodule

// CHECK:      1 2 1
// CHECK-NEXT: 1 2 1
// CHECK-NEXT: 1 3 2
// CHECK-NEXT: 2 4 4
// CHECK-NEXT: 2 5 5
