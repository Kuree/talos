// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/wave.evcd
// RUN: FileCheck %s --check-prefix=SHAPE < %t/wave.evcd
// RUN: FileCheck %s --check-prefix=VCD < %t/wave.vcd

// The output z of the selected instance is connected straight to the parent's
// net p, so z is a net identity backed by p. $dumpports dumps every port of
// the instance (IEEE 1800-2023 21.7.3.1, lrm-2023.txt:45758-45759), and the
// EVCD states follow 21.7.4.3.1 (lrm-2023.txt:46156-46202; input a: D/U,
// output z: L/H). $dumpvars(0, first) dumps every variable of the instance
// (21.7.1.2, lrm-2023.txt:45099-45100), z included. The LRM does not order
// the entries of one time step: CHECK finds each entry in its step and SHAPE
// requires exactly two entries per step.

module cellx(input logic a, output wire z);
  assign z = a;
endmodule

module top;
  logic a = 0;
  wire p;
  cellx first(a, p);
  initial begin
    $dumpports(first, "wave.evcd");
    $dumpfile("wave.vcd");
    $dumpvars(0, first);
    #1 if (p !== 0) $fatal(1, "initial p=%b", p);
    a = 1;
    #1 if (p !== 1) $fatal(1, "changed p=%b", p);
    $finish;
  end
endmodule

// CHECK: $scope module first $end
// CHECK-NEXT: $var port 1 <0 a $end
// CHECK-NEXT: $var port 1 <1 z $end
// CHECK-NEXT: $upscope $end
// CHECK: #0
// CHECK-NEXT: $dumpports
// CHECK-DAG: {{^}}pL 6 0 <1{{$}}
// CHECK-DAG: {{^}}pD 6 0 <0{{$}}
// CHECK: {{^}}$end
// CHECK-NEXT: #1
// CHECK-DAG: {{^}}pH 0 6 <1{{$}}
// CHECK-DAG: {{^}}pU 0 6 <0{{$}}

// SHAPE: #0
// SHAPE-NEXT: $dumpports
// SHAPE-NEXT: {{^p. 6 0 <[01]$}}
// SHAPE-NEXT: {{^p. 6 0 <[01]$}}
// SHAPE-NEXT: $end
// SHAPE-NEXT: #1
// SHAPE-NEXT: {{^p. 0 6 <[01]$}}
// SHAPE-NEXT: {{^p. 0 6 <[01]$}}
// SHAPE-NEXT: {{^}}$vcdclose

// VCD: $scope module first $end
// VCD-NEXT: $var wire 1 {{[^ ]+}} a $end
// VCD-NEXT: $var wire 1 [[Z:[^ ]+]] z $end
// VCD-NEXT: $upscope $end
// VCD: $dumpvars
// VCD: {{^}}0[[Z]]{{$}}
// VCD: #1
// VCD: {{^}}1[[Z]]{{$}}
