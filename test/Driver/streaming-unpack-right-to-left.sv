// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.2–11.4.14.3 (LRM lines 18807–18810,
// 18823–18829) reverses blocks and preserves their internal bit order. Unpack
// restores the leading partial block and preserves both unknown states.
module top;
  logic [9:0] partial, partial_packed, partial_result;
  logic [7:0] aligned, aligned_packed, aligned_result;
  initial begin
    partial = 10'b11_00xz_1101;
    aligned = 8'b1010_0011;
    partial_packed = {<<4{partial}};
    aligned_packed = {<<4{aligned}};
    {<<4{partial_result}} = partial_packed;
    {<<4{aligned_result}} = aligned_packed;
    $display("partial packed=%b unpacked=%b", partial_packed, partial_result);
    $display("aligned packed=%b unpacked=%b", aligned_packed, aligned_result);
    $finish;
  end
endmodule

// CHECK: partial packed=110100xz11 unpacked=1100xz1101
// CHECK-NEXT: aligned packed=00111010 unpacked=10100011
