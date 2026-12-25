// RUN: talos -O0 -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 21.3.3, 21.2.1.6: the format of $sformatf can be a value that
// only the run shows. An argument then keeps what %p needs to print it as with
// a literal format: a string is printed as a literal (flag 128), a packed
// structure, enum or string literal comes with the text of its pattern (1024),
// and an array of bytes is an array, not its text (16); one of enums that are
// bytes comes with its pattern as well (1040). The pattern of any other aggregate
// is for %p alone (16384).
// So is an array whose elements are no characters, which can be empty (16400).
// As an extension, the net of a structure of one bit keeps its strength (2048).
module top;
  typedef struct packed {bit a; logic [2:0] b;} pair;
  typedef enum {RED, GREEN} color;
  string format = "%p", s = "abc", target;
  pair p;
  color c;
  byte bytes[3];
  pair queue[$];
  chandle handle;
  typedef enum byte {CYAN = 67} letter;
  letter letters[2];
  typedef struct packed {logic a;} bit_pair;
  wire bit_pair net;
  initial target = $sformatf(format, s);
  initial target = $sformatf(format, p);
  initial target = $sformatf(format, c);
  initial target = $sformatf(format, "abc");
  initial target = $sformatf(format, bytes);
  initial target = $sformatf(format, queue);
  initial target = $sformatf(format, handle);
  initial target = $sformatf(format, letters);
  int numbers[];
  initial target = $sformatf(format, net);
  initial target = $sformatf(format, numbers);
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 136]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[PAIR:.*]] = simulation.string.output_format {{.*}}flags = [32, {{.*}}]
// CHECK: simulation.string.output_format {{.*}}, %[[PAIR]]) radix = <decimal> flags = [40, 1024]
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 1025]
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 1024]
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 17]
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 16392]
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 16392]
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: %[[LETTERS:.*]] = simulation.string.output_format {{.*}}flags = [32, {{.*}}]
// CHECK: simulation.string.output_format {{.*}}, %[[LETTERS]]) radix = <decimal> flags = [40, 1041]
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 3072]
// CHECK-LABEL: simulation.func private @unit_11(
// CHECK: simulation.string.output_format {{.*}}flags = [40, 16401]
