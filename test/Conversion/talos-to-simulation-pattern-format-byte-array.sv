// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 21.2.1.6: %p prints an unpacked array as an assignment
// pattern of its elements, and a byte array is no exception: '{1, 1}, not
// the characters of its bytes. %s still prints the bytes as a string.

module top;
  byte d[2] = '{2{1}};
  initial begin
    $display("%p", d);
    $display("%s", d);
  end
endmodule

// CHECK-DAG: %[[PATTERN:.*]] = simulation.bytes.constant "'{%p, %p}"
// CHECK: %[[FIRST:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<i8> -> i8
// CHECK: %[[SECOND:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<i8> -> i8
// CHECK: %[[TEXT:.*]] = simulation.string.output_format %arg0(%[[PATTERN]], %[[FIRST]], %[[SECOND]])
// CHECK: simulation.display %arg0 to %{{.*}}(%{{.*}}, %[[TEXT]])
// CHECK: %[[BYTES:.*]] = simulation.string.from_packed
// CHECK: simulation.display %arg0 to %{{.*}}(%{{.*}}, %[[BYTES]])
