// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

module top;
  typedef union tagged { int q[$]; logic [136:0] bits; } value_t;
  value_t x, y, a[2], list[$];
  int row[$] = {3};
  initial begin
    x = tagged q row;
    list.push_back(x);
    y <= x;
    a <= #2 '{x, tagged bits ('1)};
    x.q[0] = 4;
    #1 y.q[0] = 5;
    #2;
    // CHECK: 3 4 5 3 3 1
    $display("%0d %0d %0d %0d %0d %b", row[0], x.q[0], y.q[0],
             list[0].q[0], a[0].q[0], a[1].bits[136]);
  end
endmodule
