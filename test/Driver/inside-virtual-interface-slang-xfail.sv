// XFAIL: *
// RUN: talos -emit-talos %s -o /dev/null

// A virtual interface is a singular value (IEEE 1800-2023 6.4), so it may be the
// left operand of inside (11.4.13), which compares it with == (25.9). Slang
// reports that it is not comparable to its own type.
interface bus; endinterface
module top;
  bus instance_a();
  virtual bus a = instance_a, b;
  initial $display("%b", a inside {b, a});
endmodule
