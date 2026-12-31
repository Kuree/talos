// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Both subscripts and the member after them contribute, even in an
// unselected arm. A value argument can change inside the call (10.6, 13.5.1).
class Box;
  int x;
endclass
module top;
  typedef struct { Box item; } Holder;
  Holder one;
  Box a[2][2];
  int i, d, e;
  bit en;
  function automatic int read(int j);
    return a[i][j].x;
  endfunction
  function automatic Box pick();
    return one.item;
  endfunction
  function automatic int get(); return pick().x; endfunction
  function automatic int choose(int k);
    k++;
    return a[i][k].x;
  endfunction
  initial begin
    a[0][0] = new;
    a[0][1] = new;
    one.item = new;
    force d = (en ? read(i+0) : get()) + int'($time);
    assign e = choose(i);
    #1 a[0][0].x = 7;
    #1 $display("%0d %0d", d, e);
    a[0][1].x = 8;
    #1 $display("%0d %0d", d, e);
    one.item.x = 9;
    #1 $display("%0d %0d", d, e);
    en = 1;
    #1 $display("%0d %0d", d, e);
    // CHECK: 1 0
    // CHECK-NEXT: 1 8
    // CHECK-NEXT: 12 8
    // CHECK-NEXT: 11 8
  end
endmodule
