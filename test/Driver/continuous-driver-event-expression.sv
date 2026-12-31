// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s

// Each assignment changes one bit. In either order the reduction rises
// and falls, and each listener needs just one edge (4.7, 9.4.2).
// CHECK: 11 11 11 11
module top;
  bit go;
  wire [1:0] w;
  logic [1:0] v;
  assign w[0] = go;
  assign w[1] = go;
  assign v[0] = go;
  assign v[1] = go;
  bit wr, wf, vr, vf;
  initial begin #2; @(posedge (^w)); wr = 1; end
  initial begin #2; @(negedge (^w)); wf = 1; end
  initial begin #2; @(posedge (v == 1 || v == 2)); vr = 1; end
  initial begin #2; @(negedge (v == 1 || v == 2)); vf = 1; end
  initial begin
    #5 go <= 1;
    #1 $display("%b%b %b%b %b %b", wr, wf, vr, vf, w, v);
    $finish(0);
  end
endmodule
