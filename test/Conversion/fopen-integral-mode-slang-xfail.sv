// XFAIL: *
// IEEE 1800-2023 21.3.1 (lrm-2023.txt:43843-43847) permits $fopen's filename and type to be integral expressions containing a character string.
// Slang v12.2 reports no implicit conversion from 'logic[31:0]' to 'string' for the integral type argument.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  logic [31:0] mode = "w+";
  int fd;
  initial fd = $fopen("source.txt", mode);
endmodule
