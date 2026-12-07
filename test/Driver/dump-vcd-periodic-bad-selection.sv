// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: talos -O3 %s -o %t/bad.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/bad.sim > %t/out.txt 2>&1
// RUN: FileCheck %s < %t/out.txt
// RUN: FileCheck %s --check-prefix=VCD < %t/bad.vcd

// IEEE 1800-2023 21.7.1.2: $dumpvars names modules and variables. A string has
// no VCD type (Table 21-11, lrm-2023.txt:46290-46332), so naming one selects
// nothing: the waveform declares no variable, nothing is reported, and the
// generated periodic loop keeps ending its slots in the dump hook (one
// preparation). A name that is neither a module nor a variable is a compile
// error; the runtime's rejection of an unknown selection is covered by
// VCDTest.SelectingAMissingScopeIsRejected, and the loop leaving its hooks
// once the file closes by dump-vcd-periodic-limit.sv.
module top;
  logic clk = 0;
  logic [7:0] cnt = 0;
  string s = "hi";
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 1;
  initial begin
    $dumpfile("bad.vcd");
    $dumpvars(0, top.s);
    #100 $display("cnt=%0d", cnt);
    $finish;
  end
endmodule

// CHECK-NOT: talos:
// CHECK-NOT: error
// CHECK: cnt=10
// CHECK: talos-signal-diagnostics {{.*}}periodic_preparations=1{{ }}

// VCD-NOT: $var
// VCD: $enddefinitions $end 
