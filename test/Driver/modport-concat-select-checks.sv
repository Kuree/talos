// RUN: talos -O3 %s -o %t
// RUN: not --status=19 %t +TAG 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=SIZE
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: not --status=19 %t +TAG 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=SIZE

// IEEE 1800-2023 25.5.4: a select of a modport expression evaluates all of the
// expression. So the checks of an operand that the select leaves out are made:
// that of a tagged union member (11.9) and that of the size of a bit-stream
// cast (6.24.3).
// TAG-NOT: unexpected
// TAG: tagged union member access selected an inactive member
// SIZE-NOT: unexpected
// SIZE: bit-stream cast source and destination widths differ

interface Bus;
  typedef union tagged packed { bit [3:0] a; bit [3:0] b; } U;
  typedef bit [15:0] Word;
  U u;
  byte payload[];
  bit [7:0] d;
  modport tag(input .p({u.a, d}));
  modport cast(input .p({Word'(payload), d}));
endinterface

module TagReader(Bus.tag b);
  initial if ($test$plusargs("TAG")) #2 $display("unexpected %h", b.p[2:1]);
endmodule

module CastReader(Bus.cast b);
  initial if (!$test$plusargs("TAG")) #2 $display("unexpected %h", b.p[2:1]);
endmodule

module top;
  Bus bus();
  TagReader tag_reader(bus);
  CastReader cast_reader(bus);
  initial begin
    bus.u = tagged b 4'h9;
    bus.payload = new[1];
  end
endmodule
