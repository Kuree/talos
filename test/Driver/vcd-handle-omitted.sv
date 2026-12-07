// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/waves.vcd
// RUN: FileCheck %s --check-prefix=EVCD < %t/ports.evcd

// Table 21-11 (lrm-2023.txt:46290-46332) maps only basic types, 21.7 defines
// no VCD form for a class handle, queue, dynamic or associative array,
// chandle, mailbox, semaphore, process or virtual interface, and unpacked
// arrays are not dumped (46345). The project reads that unspecified case as:
// such a variable, unpacked struct member or array element is left out, as a
// string is, rather than dumped as the bits of its 64-bit handle. A struct or
// array that holds nothing else is left out whole. Naming an omitted variable
// in $dumpvars selects nothing and does not stop the dump. EVCD lists u's
// ports, not its handle variables.

class C;
  int x;
endclass

interface ifc;
  logic s;
endinterface

module sub(input logic k, output int o);
  int iq[$];
  C ih;
  assign o = k ? 7 : 6;
endmodule

module top;
  int q[$];
  int dyn[];
  int aa[string];
  C h;
  chandle ch;
  mailbox #(int) mb;
  semaphore sm;
  process p;
  virtual ifc vi;
  string s;
  int qa [0:1][$];
  C ha [0:1];
  struct {int n; int q[$]; C h; chandle c; string t;} mix;
  struct {C h; int d[];} only_handles;
  logic k = 0;
  int o;
  ifc i0();
  sub u(.k(k), .o(o));
  initial begin
    $dumpfile("waves.vcd");
    $dumpvars(0, top.q);
    $dumpvars(0, top.h);
    $dumpvars(0, top.s);
    $dumpvars(0, top);
    $dumpports(u, "ports.evcd");
    q.push_back(1);
    h = new;
    mix.n = 3;
    #1 k = 1;
    q.push_back(2);
    mix.n = 4;
    #1 $finish;
  end
endmodule

// CHECK: $scope module top $end
// CHECK-NEXT: $scope module i0 $end
// CHECK-NEXT: $var reg 1 [[S:[^ ]+]] s $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope module u $end
// CHECK-NEXT: $var wire 1 [[K:[^ ]+]] k $end
// CHECK-NEXT: $var integer 32 [[O:[^ ]+]] o [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var reg 1 [[K]] k $end
// CHECK-NEXT: $scope fork mix $end
// CHECK-NEXT: $var integer 32 [[N:[^ ]+]] n [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var integer 32 [[O]] o [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $enddefinitions $end
// CHECK-NEXT: #0
// CHECK-NEXT: $dumpvars
// CHECK-DAG: {{^}}x[[S]]{{$}}
// CHECK-DAG: {{^}}0[[K]]{{$}}
// CHECK-DAG: {{^}}b110 [[O]]{{$}}
// CHECK-DAG: {{^}}b11 [[N]]{{$}}
// CHECK: {{^}}$end
// CHECK-NEXT: #1
// CHECK-DAG: {{^}}1[[K]]{{$}}
// CHECK-DAG: {{^}}b111 [[O]]{{$}}
// CHECK-DAG: {{^}}b100 [[N]]{{$}}
// CHECK-NOT: {{.}}

// EVCD: $scope module u $end
// EVCD-NEXT: $var port 1 <0 k $end
// EVCD-NEXT: $var port [31:0] <1 o $end
// EVCD-NEXT: $upscope $end
