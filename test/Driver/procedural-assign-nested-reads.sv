// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Each assignment follows its own sources, including the reads on both sides
// of another assignment in a function (4.9.2, 10.6).
class Item;
  int a, b, c, y;
endclass

module top;
  Item obj;
  int q[$] = '{1};
  int r[$] = '{0};
  int d, x, y, calls, inner_calls;
  function automatic int read_x();
    inner_calls++;
    return r[0];
  endfunction
  function automatic int read_y(); return obj.y; endfunction
  function automatic int read_item(int size);
    int t;
    calls++;
    t = size + obj.a;
    assign x = read_x();
    t += obj.b;
    force y = read_y();
    return t + obj.c;
  endfunction

  initial begin
    obj = new;
    assign d = read_item(q.size());
    q.push_back(2);
    #1 $display("size %0d", d);
    obj.a = 10;
    #1 $display("first %0d", d);
    obj.b = 20;
    #1 $display("middle %0d", d);
    obj.c = 30;
    #1 $display("last %0d", d);
    r[0] = 4;
    #1 $display("queue %0d %0d %0d", x, calls, inner_calls);
    obj.y = 5;
    #1 $display("inner %0d %0d %0d %0d", x, y, d, calls);
    // CHECK: size 2
    // CHECK-NEXT: first 12
    // CHECK-NEXT: middle 32
    // CHECK-NEXT: last 62
    // CHECK-NEXT: queue 4 5 6
    // CHECK-NEXT: inner 4 5 62 5
  end
endmodule
