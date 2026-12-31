// RUN: talos %s -o %t && %t 2>%t.err | FileCheck %s && FileCheck %s --check-prefix=WARN < %t.err
// RUN: talos --two-state %s -o %t && %t 2>%t.err | FileCheck %s && FileCheck %s --check-prefix=WARN < %t.err

// 7.8.4, 7.8.6. The cast to int clears X. The narrower key drops Z.
module top;
  int a[int], b[logic [1:0]];
  function automatic logic [3:0] key();
    $write("K");
    return 4'b0z01;
  endfunction
  initial begin
    a[1] = 7;
    b[1] = 8;
    $display("%0d", a[4'b0x01]);
    a[4'b0x01] = 9;
    $display("%0d", b[key()]);
    b[key()] = 9;
    $display("%0d %0d", a[1], b[1]);
  end
endmodule
// CHECK: 0
// CHECK: K0
// CHECK: K7 8
// WARN-COUNT-4: warning: associative array operation ignored because the key contains X or Z bits
