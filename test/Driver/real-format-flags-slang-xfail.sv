// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 21.2.1.1: the real formats have the full formatting
// capabilities of the C language, which include the + flag. Slang v12.2
// reports an unknown format specifier.
module top;
  initial $display("[%+8.2f]", 1.5);
endmodule
