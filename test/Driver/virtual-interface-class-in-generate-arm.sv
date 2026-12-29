// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 8.3, 25.9, 27.5: a class (including a parameterized class)
// declared in each arm of a generate block may hold a virtual interface
// specialization whose first synthetic instance was created inside an
// inactive arm.

interface bus #(int W);
  logic [W-1:0] d;
  modport mp(input d);
endinterface

module m #(bit K);
  int o, om, og;
  if (K) begin : g
    localparam int N = 3;
    class C;
      virtual bus #(3) v;
      virtual bus #(3).mp vm;
    endclass
    class Box #(int P = N);
      virtual bus #(P) v;
    endclass
    bus #(3) i();
    C c = new;
    Box #(N) bx = new;
    initial begin
      c.v = i;
      c.vm = i;
      bx.v = i;
      #2;
      o = c.v.d;
      om = c.vm.d;
      og = bx.v.d;
    end
  end else begin : g
    localparam int N = 5;
    class C;
      virtual bus #(5) v;
      virtual bus #(5).mp vm;
    endclass
    class Box #(int P = N);
      virtual bus #(P) v;
    endclass
    bus #(5) i();
    C c = new;
    Box #(N) bx = new;
    initial begin
      c.v = i;
      c.vm = i;
      bx.v = i;
      #2;
      o = c.v.d;
      om = c.vm.d;
      og = bx.v.d;
    end
  end
endmodule

module nested #(bit A, bit B);
  int o;
  if (A) begin : outer
    if (B) begin : inner
      class C;
        virtual bus #(4) v;
      endclass
      bus #(4) i();
      C c = new;
      initial begin
        c.v = i;
        #2 o = c.v.d;
      end
    end
  end else begin : outer
    initial o = 99;
  end
endmodule

module top;
  m #(0) a();
  m #(1) b();
  nested #(0, 1) n0();
  nested #(1, 1) n1();
  initial begin
    #1;
    a.g.i.d = '1;
    b.g.i.d = '1;
    n1.outer.inner.i.d = '1;
    #3;
    // CHECK: 31 31 31 7 7 7 99 15
    $display("%0d %0d %0d %0d %0d %0d %0d %0d",
             a.o, a.om, a.og, b.o, b.om, b.og, n0.o, n1.o);
  end
endmodule
