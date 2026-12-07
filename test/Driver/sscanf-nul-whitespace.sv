// RUN: talos -O1 %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 21.3.4.3 (lrm-2023.txt:44131-44146, 44169-44172).
// NUL separates input fields, except that %c reads it as a character.
// CHECK: packed=2:12:3
// CHECK-NEXT: fixed=2:12:3
// CHECK-NEXT: dynamic=2:12:3
// CHECK-NEXT: queue=2:12:3
// CHECK-NEXT: character=1:0
// CHECK-NEXT: empty-literal=-1:99
// CHECK-NEXT: nul-literal=2:12:3
// CHECK-NEXT: padded-character=1:0 padded-word=1:A
// CHECK-NEXT: all-nul=-1:77 unknown=-1:-1:77
// CHECK-NEXT: trailing=1:42:88
// CHECK-NEXT: ordinary=1:123

module top;
  byte fixed_bytes [0:3] = '{49, 50, 0, 51};
  byte dynamic_bytes [] = '{49, 50, 0, 51};
  byte queued_bytes [$] = '{49, 50, 0, 51};
  bit [31:0] packed_bytes = {8'd49, 8'd50, 8'd0, 8'd51};
  string ordinary, word;
  bit [31:0] padded = "A";
  bit [31:0] zeros = 0;
  bit [23:0] trailing = {"42", 8'h00};
  logic [15:0] with_x = {8'hxx, "7"};
  logic [15:0] with_z = {"7", 8'hzz};
  int x_status, z_status;
  int n, a, b;
  byte null_byte = 0;
  int character = 99;
  initial begin
    n = $sscanf(packed_bytes, "%d%d", a, b);
    $display("packed=%0d:%0d:%0d", n, a, b);
    a = 0; b = 0;
    n = $sscanf(fixed_bytes, "%d%d", a, b);
    $display("fixed=%0d:%0d:%0d", n, a, b);
    a = 0; b = 0;
    n = $sscanf(dynamic_bytes, "%d%d", a, b);
    $display("dynamic=%0d:%0d:%0d", n, a, b);
    a = 0; b = 0;
    n = $sscanf(queued_bytes, "%d%d", a, b);
    $display("queue=%0d:%0d:%0d", n, a, b);
    n = $sscanf(null_byte, "%c", character);
    $display("character=%0d:%0d", n, character);
    character = 99;
    n = $sscanf("", "%c", character);
    $display("empty-literal=%0d:%0d", n, character);
    a = 0;
    b = 0;
    n = $sscanf("12\0003", "%d%d", a, b);
    $display("nul-literal=%0d:%0d:%0d", n, a, b);
    // Integral assignment left-pads with zeros (11.10.2,
    // lrm-2023.txt:19698-19703). %c reads that pad and %s skips it.
    n = $sscanf(padded, "%c", character);
    $write("padded-character=%0d:%0d ", n, character);
    n = $sscanf(padded, "%s", word);
    $display("padded-word=%0d:%s", n, word);
    a = 77;
    n = $sscanf(zeros, "%d", a);
    // X/Z in scan input return EOF (21.3.4.3, lrm-2023.txt:44289-44290).
    x_status = $sscanf(with_x, "%d", a);
    z_status = $sscanf(with_z, "%d", a);
    $display("all-nul=%0d:%0d unknown=%0d:%0d:%0d", n, a, x_status,
             z_status, a);
    b = 88;
    n = $sscanf(trailing, "%d%d", a, b);
    $display("trailing=%0d:%0d:%0d", n, a, b);
    ordinary = string'(packed_bytes);
    n = $sscanf(ordinary, "%d", a);
    $display("ordinary=%0d:%0d", n, a);
    $finish;
  end
endmodule
