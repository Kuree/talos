// RUN: talos -O3 --explain-scheduler %s -o %t.sim 2> %t.plan
// RUN: FileCheck %s --allow-empty --check-prefix=OFF < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=read --explain-scheduler %s -o %t.read 2>&1 | FileCheck %s --check-prefix=READ

// The real counter keeps a runtime subscription. The generated clock loop
// must run alongside it and the SV call must see the committed NBAs (35.7,
// 4.4.2.4). A read link keeps the export callable even if it elides VPI
// reflection because no application is linked (35.5.3).
// OFF-NOT: C code can call an exported subroutine
// READ: dpi-export-clock-loop.sv:[[#@LINE+12]]:{{[0-9]+}}: remark: the fast clock loop stops while other processes wait: C code can call an exported subroutine
// CHECK-DAG: count=160 seen=10
// CHECK-DAG: periodic_slot_drains={{[1-9][0-9]*}}
module top;
  bit clk;
  int q[16];
  real seen;
  always #5 clk = ~clk;
  for (genvar i = 0; i < 16; ++i)
    always @(posedge clk) q[i] <= q[i] + i + 1;
  initial forever @(posedge clk) seen += 1.0;
  export "DPI-C" function count;
  function automatic int count();
    return q[15];
  endfunction
  initial begin
    repeat (10) @(negedge clk);
    $display("count=%0d seen=%0.0f", count(), seen);
    $finish;
  end
endmodule
