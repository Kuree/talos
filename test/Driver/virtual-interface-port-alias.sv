// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A ref port of an interface, and an output port of type event, is the variable
// that it connects to (IEEE 1800-2023 23.3.3.2, 6.5). A virtual interface names
// that of the instance it holds (25.9).
interface source(output event o); endinterface
interface shared(ref int r, ref event e, output event unused); endinterface
interface outer(output event o); source inner(o); endinterface

module top;
  event a, b, c, d;
  int m = 1, n = 2, got;
  source i(a), j(b);
  shared p(m, c, ), q(n, d, );
  outer nested(c);
  virtual source v;
  virtual shared w;
  always_comb if (w != null) got = w.r;
  initial begin
    v = i; w = p;
    #1 fork
      begin @(v.o); $display("%0t v.o", $time); end
      begin @(b); $display("%0t b", $time); end
      begin @(w.e); $display("%0t w.e", $time); end
    join_none
    // CHECK: 2 v.o
    #1 -> a;
    // CHECK-NEXT: 3 b
    #1 v = j; -> v.o;
    // CHECK-NEXT: 4 w.e
    #1 -> nested.inner.o;
    // CHECK-NEXT: {{^}}1{{$}}
    #1 $display("%0d", got);
    // CHECK-NEXT: {{^}}5{{$}}
    m = 5; #1 $display("%0d", got);
    // CHECK-NEXT: {{^}}5{{$}}
    n = 6; #1 $display("%0d", got);
    // CHECK-NEXT: 7 7
    w.r = 7; #1 $display("%0d %0d", m, got);
    // CHECK-NEXT: {{^}}6{{$}}
    w = q; #1 $display("%0d", got);
    // CHECK-NEXT: 7 7
    w.r++; #1 $display("%0d %0d", n, got);
    $finish(0);
  end
endmodule
