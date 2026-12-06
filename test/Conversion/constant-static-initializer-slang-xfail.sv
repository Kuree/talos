// XFAIL: *
// IEEE 1800-2023 13.4.3 (lrm-2023.txt:22360–22362): each elaboration-time call initializes its local static variables.
// Slang 12.2.0+0 warns that the initializer is skipped and returns 5 and 9.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  function int add(int value);
    static int offset = 1;
    offset += value;
    return offset;
  endfunction
  localparam int A = add(5), B = add(9);
  if (A != 6 || B != 10)
    $error("constant calls should give 6 and 10, got %0d and %0d", A, B);
endmodule
