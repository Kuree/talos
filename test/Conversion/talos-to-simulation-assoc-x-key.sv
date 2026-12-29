// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.8.4: a four-state index of an associative array with an
// integral index type is invalid when it contains X or Z, even when the cast to
// the index type, such as int, would turn it into a valid key. The lookup keeps
// the index four-state, so that the runtime warns and ignores the operation
// (7.8.6), instead of using the key with each X bit read as 0.

module top(input logic [3:0] nibble, input logic [63:0] wide,
           input bit [3:0] known);
  int by_int[int];
  int by_bits[bit [3:0]];
  int by_logic[logic [3:0]];
  int result;
  bit present;

  // CHECK-LABEL: simulation.func private @unit_0(
  // CHECK: %[[KEY:.+]] = simulation.logic.resize %{{.+}} : !simulation.logic<4> -> !simulation.logic<32>
  // CHECK: simulation.assoc.read %{{.+}}, %[[KEY]] {simulation.assoc_read_site = {{[0-9]+}} : i32} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> i32
  initial result = by_int[nibble];

  // CHECK-LABEL: simulation.func private @unit_1(
  // CHECK: simulation.assoc.write %{{.+}}, %{{.+}}, %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>, i32) -> ()
  initial by_int[nibble] = 1;

  // CHECK-LABEL: simulation.func private @unit_2(
  // CHECK: simulation.assoc.exists %{{.+}}, %{{.+}} : (!simulation.assoc_array<i4, i32, false, false>, !simulation.logic<4>) -> i1
  initial present = by_bits.exists(nibble);

  // CHECK-LABEL: simulation.func private @unit_3(
  // CHECK: simulation.assoc.delete %{{.+}}, %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> ()
  initial by_int.delete(nibble);

  // An X bit that the cast to the index type truncates still makes the index
  // invalid: the key becomes all X.
  // CHECK-LABEL: simulation.func private @unit_4(
  // CHECK: %[[KNOWN:.+]] = simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<64>, !simulation.logic<64>) -> i1
  // CHECK: %[[WIDE_KEY:.+]] = arith.select %[[KNOWN]], %{{.+}}, %{{.+}} : !simulation.logic<32>
  // CHECK: simulation.assoc.read %{{.+}}, %[[WIDE_KEY]] {simulation.assoc_read_site = {{[0-9]+}} : i32} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> i32
  initial result = by_int[wide];

  // CHECK-LABEL: simulation.func private @unit_5(
  // CHECK: %[[TRUNCATED:.+]] = arith.select %{{.+}}, %{{.+}}, %{{.+}} : !simulation.logic<4>
  // CHECK: simulation.assoc.write %{{.+}}, %[[TRUNCATED]], %{{.+}} : (!simulation.assoc_array<!simulation.logic<4>, i32, false, false>, !simulation.logic<4>, i32) -> ()
  initial by_logic[wide] = 2;

  // A two-state index needs no check.
  // CHECK-LABEL: simulation.func private @unit_6(
  // CHECK-NOT: simulation.logic
  // CHECK: simulation.assoc.read %{{.+}}, %{{.+}} {simulation.assoc_read_site = {{[0-9]+}} : i32} : (!simulation.assoc_array<i32, i32, true, false>, i32) -> i32
  initial result = by_int[known];

  final $display("%p %p %p %0d %0d", by_int, by_bits, by_logic, result, present);
endmodule
