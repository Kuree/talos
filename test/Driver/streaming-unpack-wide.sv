// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t +stream=000102030405060708090a0b0c0d0e0f101112131415161718 +large=111122223333444455556666777788889999aaaa0123456789abcdef00112233445566778899aabb00112233445566778899 | FileCheck %s

// IEEE 1800-2023 11.4.14.2–11.4.14.3 (LRM lines 18804–18810 and
// 18823–18829) preserves bits within each block. Exercise 25 complete byte
// blocks and a stream with 160-bit slices and an 80-bit partial block.
module top;
  bit [199:0] source, packed_bytes, forward, reversed, round_trip;
  bit [399:0] large_source, large_result;

  initial begin
    if (!$value$plusargs("stream=%h", source) ||
        !$value$plusargs("large=%h", large_source))
      $fatal(1, "missing stream inputs");
    packed_bytes = {<<8{source}};
    {>>{forward}} = source;
    {<<8{reversed}} = source;
    {<<8{round_trip}} = packed_bytes;
    {<<160{large_result}} = large_source;
    $display("forward=%h", forward);
    $display("reversed=%h", reversed);
    $display("round_trip=%h", round_trip);
    $display("large=%h", large_result);
    $finish;
  end
endmodule

// CHECK: forward=000102030405060708090a0b0c0d0e0f101112131415161718
// CHECK-NEXT: reversed=1817161514131211100f0e0d0c0b0a09080706050403020100
// CHECK-NEXT: round_trip=000102030405060708090a0b0c0d0e0f101112131415161718
// CHECK-NEXT: large=001122334455667788990123456789abcdef00112233445566778899aabb111122223333444455556666777788889999aaaa
