// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full -O1 %s -o %t/vpi
// RUN: %t/vpi | FileCheck %s

// An event of an interface that is assigned is a variable of the interface
// (IEEE 1800-2023 15.5.5) in the design that --vpi=full describes, also in a
// generate block and in a nested instance.
interface leaf;
  event e, f;
  int n;
  initial #0 forever @(e) n++;
  initial begin
    e = f;
    #1 ->f;
  end
endinterface
interface ifc;
  leaf l0();
  event e, f;
  int n;
  for (genvar i = 0; i < 2; i++) begin : g
    event e;
    int n;
    initial begin
      e = f;
      forever @(e) n++;
    end
  end
  initial begin
    e = f;
    #1 ->f;
  end
  initial #0 forever @(e) n++;
endinterface
module top;
  ifc i0();
  initial begin
    #2;
    // CHECK: 1 1 1 1
    $display("%0d %0d %0d %0d", i0.n, i0.g[0].n, i0.g[1].n, i0.l0.n);
    $finish(0);
  end
endmodule
