// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The evaluated arm reads through an automatic copy. Changing the
// unevaluated arm must still refresh the time in the sum (4.9.2, 10.6).
class Box;
  int x;
endclass
module top;
  Box data;
  int q[$] = '{1};
  bit sel;
  int y;

  function automatic Box pick();
    return data;
  endfunction
  function automatic int read();
    Box copy = pick();
    return sel ? q[0] : copy.x;
  endfunction
  initial begin
    data = new;
    assign y = read() + int'($time);
    #1 data.x = 10;
    #1 $display("%0d", y);
    q[0] = 20;
    #1 $display("%0d", y);
    data.x = 30;
    #1 $display("%0d", y);
    // CHECK: 11
    // CHECK-NEXT: 12
    // CHECK-NEXT: 33
  end
endmodule
