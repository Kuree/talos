// RUN: talos -O3 %s -o %t && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_IMPORTS=1 %t 2>&1 | FileCheck %s
// RUN: talos -O0 --two-state %s -o %t.two && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_IMPORTS=1 %t.two 2>&1 | FileCheck %s

// Queue elements and class properties take the array's value at the
// assignment (IEEE 1800-2023 7.6, 7.10.2.2, 7.10.2.7, 10.4.1).
// CHECK-DAG: copied 42 43 44 45
// CHECK-DAG: talos-range-sync ranged={{[1-9][0-9]*}} whole=1
module top;
  // Keep the two arrays above the full-copy limit even in two-state mode.
  typedef int row[0:256];
  typedef logic [31:0] words[0:256];
  class box;
    row data;
    words rows[0:1];
  endclass
  box b;
  row a, q[$];
  words w;
  bit clk, rst;
  always #5 clk = !clk;
  always @(posedge clk) begin
    q.push_back(a);
    a[128]++;
    q.insert(0, a);
    a[128]++;
    b.data = a;
    b.rows[rst] = w;
    rst <= !rst;
  end
  // An attempt spanning two ticks needs a runtime observer of rst (16.12).
  assert property (@(posedge clk) disable iff (rst) 1 |=> 1);
  initial begin
    b = new;
    a[128] = 42;
    w[128] = 45;
    #7 $display("copied %0d %0d %0d %0d", q[1][128], q[0][128],
                b.data[128], b.rows[0][128]);
    $finish;
  end
endmodule
