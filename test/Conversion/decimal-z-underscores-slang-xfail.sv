// XFAIL: *
// IEEE 1800-2023 5.7.1 (lrm-2023.txt:4397–4401): underscores are ignored and a lone z fills the decimal literal with high impedance.
// Slang 12.2.0+0 evaluates 7'dz__ as seven X bits.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  if (7'dz__ !== 7'dz)
    $error("underscores changed a decimal high-impedance literal");
endmodule
