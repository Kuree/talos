// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A trireg starts with the charge x (IEEE 1800-2023 6.6.4, 6.7.1). A switch
// that conducts passes it on from the start, also where no driver ever changes
// (28.7, 28.8).
module leaf(inout wire p);
  trireg (small) t;
  tran (t, p);
endmodule

module top;
  trireg (large) source;
  trireg [3:0] vector;
  wire near, far, off, on, bit_, mos, port, driven;
  tran (near, source);
  tran (near, far);
  tranif1 (off, source, 1'b0);
  tranif1 (on, source, 1'b1);
  rtran (bit_, vector[2]);
  nmos (mos, source, 1'b1);
  leaf leaf(port);
  tran (driven, vector[1]);
  assign (weak0, weak1) driven = 1;

  initial begin
    $monitor("monitor %b", near);
    #0 $display("%b %b %b %b %b %b %b", near, far, off, on, bit_, mos, port);
    #1 $display("%v %v %v %v %v %v %v %v", near, far, off, on, bit_, mos, port,
                driven);
  end
endmodule

// CHECK:      x x z x x x x
// CHECK-NEXT: monitor x
// CHECK-NEXT: LaX LaX HiZ LaX SmX LaX SmX We1
