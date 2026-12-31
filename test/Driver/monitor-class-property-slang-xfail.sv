// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 21.2.3: $monitor takes the same arguments as $display, and
// 6.21 permits references to members of dynamic variables in procedural
// blocks. Slang v12.2 rejects the class property as an automatic variable that
// cannot be traced.
class C;
  int value;
endclass
module top;
  C obj = new;
  initial $monitor("%0d", obj.value);
endmodule
