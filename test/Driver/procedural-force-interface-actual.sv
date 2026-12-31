// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The actual argument and the array element both select the new instance
// before the old instance changes (10.6, 25.9).
interface bus;
  int x;
endinterface
module top;
  bus a(), b();
  virtual bus v, array[2];
  int d, z, k, indexed;
  function automatic int read(virtual bus handle);
    return handle.x;
  endfunction
  function automatic int read_element();
    return array[1].x;
  endfunction
  function automatic int read_index();
    return array[k].x;
  endfunction
  initial begin
    a.x = 7;
    b.x = 11;
    array[1] = a;
    array[0] = a;
    v = a;
    force d = read(v) + int'($time);
    force z = read_element() + int'($time);
    force indexed = read_index() + int'($time);
    #1 v = b;
    array[1] = b;
    k = 1;
    #1 a.x = 9;
    #1 $display("%0d %0d %0d", d, z, indexed);
    b.x = 20;
    #1 $display("%0d %0d %0d", d, z, indexed);
    // CHECK: 12 12 12
    // CHECK-NEXT: 23 23 23
  end
endmodule
