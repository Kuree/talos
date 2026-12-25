// The strength of a scalar net (IEEE 1800-2023 21.2.1.4) that variable indexes
// select in a large vector or array, with several indexes, with an index that
// has a side effect and with a format that is known only at run time.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

interface bus;
  wire [1:0][0:2] v[2:4];
  assign (pull0, pull1) v[3] = 6'b011010;
endinterface

module top;
  bus i();
  virtual bus vi[2];
  wire [4999:0] vector;
  assign (supply0, supply1) vector[4999] = 1;
  assign (weak0, weak1) vector[2500] = 0;
  assign (pull0, pull1) vector[0] = 0;
  wire array[3000:0];
  assign (pull0, pull1) array[3000] = 1;
  assign (weak0, weak1) array[1499] = 0;
  assign (supply0, supply1) array[0] = 1;
  int a, b, c, calls;
  string format = "run time %v %v %0d";
  function automatic int index(int value);
    calls++;
    return value;
  endfunction
  initial begin
    vi[1] = i;
    #1;
    a = 4999; b = 2500; c = 0;
    $display("vector %v %v %v", vector[a], vector[b], vector[c]);
    a = 3000; b = 1499; c = 0;
    $display("array %v %v %v", array[a], array[b], array[c]);
    a = 1; b = 5000; c = -1;
    $display("other %v %v %v", vector[a], vector[b], array[c]);
    a = 3; b = 1; c = 1;
    $display("indexes %v %v", i.v[a][b][c], i.v[a][b][c - 1]);
    $display("effects %v", vi[index(1)].v[index(3)][b][c++]);
    $display("counts %0d %0d", calls, c);
    a = 4999;
    $display("%s", $sformatf(format, vector[a], i.v[index(3)][0][2], b));
    $display("counts %0d", calls);
  end
endmodule

// CHECK: vector Su1 We0 Pu0
// CHECK-NEXT: array Pu1 We0 Su1
// CHECK-NEXT: other HiZ StX StX
// CHECK-NEXT: indexes Pu1 Pu0
// CHECK-NEXT: effects Pu1
// CHECK-NEXT: counts 2 2
// CHECK-NEXT: run time Su1 Pu0 1
// CHECK-NEXT: counts 3
