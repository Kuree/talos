// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 21.2.3, 21.2.1.6: $monitor evaluates its arguments again at
// the end of a time step. The evaluator is a function of its own, that no
// scope names, and builds the pattern of %p there. %u of an unpacked structure
// (21.2.1.5) is one more format that is made for the operand.
module top;
  typedef struct packed {logic [7:0] data;} word_t;
  typedef struct {int a; int b;} record_t;
  word_t w;
  record_t r;
  initial $monitor("%s", $sformatf("%p", w));
  initial $monitor("%s", $sformatf("%u", r));
endmodule

// CHECK: simulation.func private @{{.*}}observer{{.*}}
// CHECK: simulation.bytes.constant "'{data:%p}"
// CHECK: simulation.string.output_format
// CHECK: simulation.func private @{{.*}}observer{{.*}}
// CHECK: simulation.bytes.constant "%u%u"
// CHECK: simulation.string.output_format
