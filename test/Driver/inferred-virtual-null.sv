// RUN: talos -O3 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: not %t 2>&1 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: not %t.bc 2>&1 | FileCheck %s

// Inference never reads the signal. Executing the body at time zero still
// diagnoses an invalid virtual interface (25.9).
interface I;
  int s;
endinterface
module top;
  virtual I bad;
  int y;
  always_comb y=bad.s;
endmodule
// WARN: always_comb does not react to changes of 'bad.s'
// CHECK: virtual interface member access used a null or invalid handle
