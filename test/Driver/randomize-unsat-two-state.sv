// RUN: talos -O0 %s -o %t.o0 2>&1 | FileCheck %s --check-prefix=WARN && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 2>&1 | FileCheck %s --check-prefix=WARN && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s 2>&1 | FileCheck %s --check-prefix=WARN && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf 2>&1 | FileCheck %s --check-prefix=WARN && %t.vf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen 2>&1 | FileCheck %s --check-prefix=WARN && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc 2>&1 | FileCheck %s --check-prefix=WARN && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk 2>&1 | FileCheck %s --check-prefix=WARN && %t.chk | FileCheck %s
// REQUIRES: compiled-sampler

// IEEE 1800-2023 18.6.1: unsatisfiable enum constraints using wide casts and
// localparam arithmetic must produce the same compile-time warning in
// --two-state mode and for two-state base types as in four-state modes.
typedef logic [129:0] word_t;
typedef bit [64:0] word65_t;
typedef enum word_t {A = 1, B = 2} E;
typedef enum word65_t {A65 = 1, B65 = 2} E65;
localparam word_t HIGH = word_t'(1) << 129;
localparam word65_t HIGH65 = word65_t'(1) << 64;

class CastOnly;
  rand E e;
  constraint c { e == word_t'(5); }
endclass

class HighBit;
  rand E e;
  constraint c { e == (HIGH | word_t'(1)); }
endclass

class MixedVars;
  rand E e;
  rand bit [3:0] x;
  constraint c { x == 11; e == (HIGH | word_t'(1)); }
endclass

class InlineTarget;
  rand E65 e;
endclass

class Satisfiable;
  rand E e;
  constraint c { e == word_t'(2); }
endclass

module top;
  CastOnly c1 = new;
  HighBit c2 = new;
  MixedVars c3 = new;
  InlineTarget c4 = new;
  Satisfiable c5 = new;
  initial begin
    int r1, r2, r3, r4, r5;
    c1.e = A; c2.e = A; c3.e = A; c4.e = A65; c5.e = A;
    // WARN: [[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    r1 = c1.randomize();
    // WARN: [[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    r2 = c2.randomize();
    // WARN: [[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    r3 = c3.randomize();
    // WARN: [[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    r4 = c4.randomize() with { e == (HIGH65 | word65_t'(1)); };
    // WARN-NOT: warning: these constraints cannot all hold
    r5 = c5.randomize();
    $display("r=%0d %0d %0d %0d %0d e=%0d %0d %0d %0d %0d",
             r1, r2, r3, r4, r5, c1.e, c2.e, c3.e, c4.e, c5.e);
  end
  // CHECK: r=0 0 0 0 1 e=1 1 1 1 2
endmodule
