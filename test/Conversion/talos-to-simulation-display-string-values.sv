// RUN: talos -emit-sim %s -o - 2> %t.err | FileCheck %s
// RUN: FileCheck --check-prefix=WARN %s < %t.err

// IEEE 1800-2023 21.2.1: % specifies a format in a string literal argument
// only. The value of any other string expression is an item of its own (flag 8)
// and never a format, in every position. $sformatf takes a format from a value
// (21.3.3, flag 40).
module child;
  localparam string MESSAGE = "value %0d";
  localparam string HALF = "50% done";
  int x;
  initial begin
    $display(MESSAGE, x);
    $display("%s %0d", MESSAGE, x);
    $display(HALF, x);
    $display(MESSAGE);
  end
endmodule

module top;
  formats constant();
  string s = "a%d";
  int fd, x;
  bit c;
  string target;
  child first();
  child second();
  initial $display(s, x);
  initial $display("s=", s, x);
  initial $fdisplay(fd, s, x);
  initial $error(s, x);
  initial $swrite(target, s, x);
  initial $display(c ? s : "b%d", x);
  initial $display({s, "%d"}, x);
  initial $display(string'("c%d"), x);
  initial target = $sformatf(s, x);
  initial $strobe(s, x);
  initial $monitor(s, x);
  initial assert (c) else $error(s, x);
  assert property (@(posedge c) x) else $warning(s, x);
endmodule

// The format of $sformat and $sformatf can be any expression. With a constant
// value it is known here, so that %p gets a string in quotes.
module formats;
  localparam string PATTERN = "%p";
  localparam BITS = "%p";
  string s = "abc";
  string target;
  initial $sformat(target, string'("%p"), s);
  initial target = $sformatf(PATTERN, s);
  initial target = $sformatf(BITS, s);
endmodule

// One warning for a place in the source, also with several instances, and only
// where arguments follow that the value seems to format.
// WARN: 13:14{{.*}}: warning: '%' in the value of MESSAGE is printed as it is; only string literals are formats (IEEE 1800-2023 21.2.1); use $sformatf for a format in a variable
// WARN-NOT: warning:

// The constant formats
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.bytes.constant "\22%p\22"
// CHECK: simulation.string.output_format {{.*}}flags = [32, 8]
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.bytes.constant "\22%p\22"
// CHECK: simulation.string.output_format {{.*}}flags = [32, 8]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.bytes.constant "\22%p\22"
// CHECK: simulation.string.output_format {{.*}}flags = [32, 8]
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK: simulation.display {{.*}}flags = [0, 0, 1]
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK: simulation.display {{.*}}flags = [8]
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.display {{.*}}flags = [0, 8, 1]
// $fdisplay
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// $error, behind its prefix
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK: simulation.display {{.*}}flags = [0, 0, 8, 1]
// $swrite
// CHECK-LABEL: simulation.func private @unit_11(
// CHECK: simulation.string.output_format {{.*}}flags = [8, 1]
// A conditional, a concatenation and a cast
// CHECK-LABEL: simulation.func private @unit_12(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK-LABEL: simulation.func private @unit_13(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK-LABEL: simulation.func private @unit_14(
// CHECK: simulation.display {{.*}}flags = [8, 1]
// $sformatf
// CHECK-LABEL: simulation.func private @unit_15(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 1]
// $strobe and $monitor
// CHECK-LABEL: simulation.func private @unit_16.fork.
// CHECK: simulation.display {{.*}}flags = [8, 1]
// CHECK-LABEL: simulation.func private @unit_17.fork.
// CHECK: simulation.display {{.*}}flags = [8, 1]
// $error and $warning of assertions, which have the syntax of $display (20.10)
// CHECK-LABEL: simulation.func private @unit_18(
// CHECK: simulation.display {{.*}}flags = [0, 0, 8, 1]
// CHECK-LABEL: simulation.func private @unit_19.fork.
// CHECK: simulation.display {{.*}}flags = [0, 0, 8, 1]
