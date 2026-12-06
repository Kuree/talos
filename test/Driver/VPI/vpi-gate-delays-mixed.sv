// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O0 --native-scheduler=generic %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at 1 a context import gives
// not g, a gate without a delay specification (zero delays, 28.16,
// lrm-2023.txt:56479), rise 2 and fall 3 (Table 28-9, lrm-2023.txt:56495).
// Buf h, its own process at -O0, keeps zero delays, so z follows b at once
// while y falls 3 after a rises and rises 2 after it falls ($monitor, 21.2.3,
// lrm-2023.txt:43770).
// CHECK: 0 y=1 z=0
// CHECK-NEXT: 10 y=1 z=1
// CHECK-NEXT: 13 y=0 z=1
// CHECK-NEXT: 20 y=0 z=0
// CHECK-NEXT: 22 y=1 z=0
// CHECK-NOT: {{.}}
`timescale 1ns / 1ns
module top;
  reg a = 0, b = 0;
  wire y, z;
  not g(y, a);
  buf h(z, b);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t y=%b z=%b", $time, y, z);
  initial begin
    #1 if (put_gate_delays("top.g", 2, 3, 4) != 0) $fatal(1, "put");
    #9 begin a = 1; b = 1; end
    #10 begin a = 0; b = 0; end
    #10 $finish;
  end
endmodule

// Only g's process moves to bytecode, where its two drives go through its
// site. H's drives stay native: none of the gates' drives without delays runs
// on bytecode (DIAG), while the bytecode twin
// (vpi-gate-delays-mixed-bytecode.test) runs them all there.
// DIAG: talos-vpi-gate-delays sites=2 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores=2 deoptimized=0 unwritten_bytecode_stores=0{{$}}
