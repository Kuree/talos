// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.12.2 (LRM lines 10969–10972) orders comparable values.
// A relational comparison with X/Z produces X (11.4.4, lines 17885–17888).
// Retain the existing positions of these keys across multiple merge passes.
module top;
  logic [3:0] entries[$] =
      '{4'd9, 4'd3, 4'd8, 4'd1, 4'bxx01, 4'd7, 4'd1, 4'bz001,
        4'd6, 4'd2, 4'd5, 4'd2, 4'b01xz, 4'd4, 4'd3, 4'd2, 4'd9,
        4'd0, 4'bxz10, 4'd2, 4'd1};

  initial begin
    entries.sort();
    $write("runs=");
    foreach (entries[i])
      $write("%b%s", entries[i], i + 1 == entries.size() ? "\n" : ",");
    $finish;
  end
endmodule

// CHECK: runs=0001,0011,1000,1001,xx01,0001,0111,z001,0010,0010,0101,0110,01xz,0000,0010,0011,0100,1001,xz10,0001,0010
