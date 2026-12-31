// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// 16.5.1. Use the current index exactly once per selection, with the
// container contents from before any write in this step.
module top;
  int q[$] = '{1, 2}, a[] = '{3, 4};
  string s = "ab";
  int i, calls;
  bit c;
  function automatic int index_now(); calls++; return i; endfunction
  function automatic int current(); return i; endfunction
  assert property (@(posedge c) q[current()] == 2)
    $display("pass"); else $display("fail");
  initial begin
    #1 i = 1; q[1] = 5; a[1] = 6; s = "xy";
    $display("%0d %0d %0d", $sampled(q[index_now()]),
             $sampled(a[0 + index_now()]), $sampled(s[index_now()]));
    c = 1;
    #1 $display("%0d", calls);
  end
endmodule

// CHECK: 2 4 98
// CHECK-NEXT: pass
// CHECK-NEXT: 3
