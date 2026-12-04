// RUN: %split-file %s %t
// RUN: talos -emit-slang %t/a.sv %t/b.sv | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Both compilation units declare f, so one f has a private shadow component
// in its compiler path (ClassPath.h). $stacktrace (IEEE 1800-2023 20.17.2)
// names its calling scope and each caller's scope by the authored path.

// CHECK-DAG: simulation.bytes.constant "f at {{[^"]*}}a.sv:2\0Atop at {{[^"]*}}a.sv:10"
// CHECK-DAG: simulation.bytes.constant "ha at {{[^"]*}}a.sv:6\0Af at {{[^"]*}}a.sv:3\0Atop at {{[^"]*}}a.sv:10"
// CHECK-DAG: simulation.bytes.constant "f at {{[^"]*}}b.sv:2\0Atop.o at {{[^"]*}}b.sv:9"
// CHECK-DAG: simulation.bytes.constant "hb at {{[^"]*}}b.sv:6\0Af at {{[^"]*}}b.sv:3\0Atop.o at {{[^"]*}}b.sv:9"

//--- a.sv
function automatic void f();
  $stacktrace;
  ha();
endfunction
function automatic void ha();
  $stacktrace;
endfunction
module top;
  other o();
  initial f();
endmodule

//--- b.sv
function automatic void f();
  $stacktrace;
  hb();
endfunction
function automatic void hb();
  $stacktrace;
endfunction
module other;
  initial f();
endmodule
