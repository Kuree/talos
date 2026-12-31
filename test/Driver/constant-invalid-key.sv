// RUN: talos %s -o %t && %t 2>%t.err | FileCheck %s --check-prefix=FOUR && FileCheck %s --check-prefix=WARN4 < %t.err
// RUN: talos --two-state %s -o %t && %t 2>%t.err | FileCheck %s --check-prefix=TWO && FileCheck %s --check-prefix=WARN2 < %t.err

// 6.3.1, 6.11.2, 7.8.4, 7.8.6. A literal with X/Z stays invalid in both modes.
// A call returns a 2-state value under --two-state and a 4-state value otherwise.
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
// FOUR: 0
// FOUR: K0
// FOUR: K7 8
// WARN4-COUNT-4: warning: associative array operation ignored because the key contains X or Z bits
// TWO: 0
// TWO: K8
// TWO: K7 9
// WARN2-COUNT-2: warning: associative array operation ignored because the key contains X or Z bits
// WARN2-NOT: warning: associative array operation ignored because the key contains X or Z bits
