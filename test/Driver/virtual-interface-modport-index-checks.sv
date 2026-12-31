// RUN: talos -O3 %s -o %t
// RUN: not --status=19 %t +TAG 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --status=19 %t +CAST 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=NULL
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: not --status=19 %t +TAG 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --status=19 %t +CAST 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=NULL

// IEEE 1800-2023 11.3.5, 25.5.4: a constant select of a virtual-interface
// modport concatenation evaluates its index once and still makes every
// run-time check (null handle, active tagged union member, bit-stream cast).
// TAG-DAG: CALL=0
// TAG-DAG: tagged union member access selected an inactive member
// TAG-NOT: CALL=
// TAG-NOT: unexpected
// CAST-DAG: CALL=0
// CAST-DAG: bit-stream cast source and destination widths differ
// CAST-NOT: CALL=
// CAST-NOT: unexpected
// NULL-DAG: CALL=1
// NULL-DAG: virtual interface member access used a null or invalid handle
// NULL-NOT: CALL=
// NULL-NOT: unexpected

interface Bus;
  typedef union tagged packed { bit [3:0] a; bit [3:0] b; } U;
  typedef bit [15:0] Word;
  U u;
  byte payload[];
  bit [7:0] d;
  modport tag(input .p({u.a, d}));
  modport cast(input .p({Word'(payload), d}));
endinterface

module top;
  Bus b0();
  virtual Bus.tag vt[2];
  virtual Bus.cast vc[2];
  int idx0 = 0, idx1 = 1;

  function automatic int f_idx(int k);
    $display("CALL=%0d", k);
    return k;
  endfunction

  initial begin
    b0.u = tagged b 4'h9;
    b0.payload = new[1];
    b0.d = 8'h5a;
    vt[0] = b0;
    vc[0] = b0;
    if ($test$plusargs("TAG"))
      $display("unexpected %h", vt[f_idx(idx0)].p[2:1]);
    else if ($test$plusargs("CAST"))
      $display("unexpected %h", vc[f_idx(idx0)].p[2:1]);
    else
      $display("unexpected %h", vt[f_idx(idx1)].p[2:1]);
  end
endmodule
