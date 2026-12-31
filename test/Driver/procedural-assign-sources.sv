// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Time in the result makes a call for an unrelated write visible.
// Only the selected member and fixed part are sources (10.6, 25.9).
interface bus;
  int x;
endinterface
module top;
  bus a(), b();
  virtual bus v;
  int data[2], d, z;
  function automatic int sample();
    return v.x + int'($time);
  endfunction
  function automatic int nibble();
    return data[1][3:0] + int'($time);
  endfunction
  initial begin
    a.x = 10;
    b.x = 20;
    v = a;
    data[1] = 3;
    force z = sample();
    assign d = nibble();
    #1 v = b;
    #1 a.x = 99;
    data[0] = 12;
    data[1][5] = 1;
    #1 $display("%0d %0d", d, z);
    data[1] = 5;
    b.x = 30;
    #1 $display("%0d %0d", d, z);
    // CHECK: 3 21
    // CHECK-NEXT: 8 33
  end
endmodule
