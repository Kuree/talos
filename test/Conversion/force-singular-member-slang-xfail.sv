// XFAIL: *
// IEEE 1800-2023 6.4 and 10.6.2 (lrm-2023.txt:5173–5178,16464–16469): a singular variable, including a fixed aggregate member, may be forced.
// Slang 12.2.0+0 rejects the struct member with -Wbad-procedural-force.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  struct { logic value; } record;
  initial begin
    force record.value = 1'b1;
    release record.value;
  end
endmodule
