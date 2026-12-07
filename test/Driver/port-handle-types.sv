// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: not talos -DINOUT --vpi=off %s -o %t/bad 2>&1 \
// RUN:   | FileCheck %s --check-prefix=INOUT

// Each input and output port connection is a continuous assignment from
// source to sink (IEEE 1800-2023 23.3.3, lrm-2023.txt:49122-49124), so the
// formal of an input port of a handle type (string, class handle, queue,
// dynamic or associative array, mailbox) takes the actual's value and each
// change of it, and the actual of an output port takes the formal's. Without
// a port kind the input formal is a net (23.2.2.3, 48375-48376) whose only
// driver is the port connection; its value is the handle, as for a variable.
// A string's value is its characters (6.16, 6680-6683) and an implicit event
// needs a change of value (9.4.2, 14782-14784): a connection that yields a
// new string with the same characters (sc at #10 and #11; strings too long
// to share a word) does not wake @(sc).
// An inout port of a handle type is rejected: a variable is not permitted on
// either side of an inout port (49166) and a handle is not a valid data type
// for a net (6.7.1, 6115-6118).

class C;
  int x;
  function new(int v);
    x = v;
  endfunction
endclass

module sink(input string si, input C hc, input int qi[$], input int di[],
            input int ai[string], input mailbox #(int) mi, input string sc);
  always @(si) $display("%0t in si=%s", $time, si);
  always @(sc) $display("%0t in sc=%s", $time, sc);
  always @(hc) $display("%0t in hc=%0d", $time, hc == null ? -1 : hc.x);
  initial begin
    int v;
    #4 void'(mi.try_get(v));
    $display("%0t in qi=%p di=%p ai=%p mi=%0d", $time, qi, di, ai, v);
  end
endmodule

module source(output string so, output C ho, output int qo[$]);
  initial begin
    so = "out";
    ho = new(5);
    qo = '{7, 8};
  end
endmodule

`ifdef INOUT
module both(inout string io);
endmodule
`endif

module top;
  string s, so, s1, s2;
  C h, ho;
  int q[$], qo[$], d[], a[string];
  mailbox #(int) m = new;
  sink u(.si(s), .hc(h), .qi(q), .di(d), .ai(a), .mi(m), .sc({s1, s2}));
  source o(.so(so), .ho(ho), .qo(qo));
  initial begin
    #1 s = "a";
    #1 h = new(1);
    #1 q = '{1, 2};
    d = '{3, 4};
    a["k"] = 9;
    void'(m.try_put(6));
    #2 s = "b";
    #1 h = new(2);
    #1 h = null;
    #1 $display("%0t out so=%s ho=%0d qo=%p", $time, so, ho.x, qo);
    #1 s1 = "abcdefghijklmnopqrstuvwxyz";
    #1 s1 = "abcdefghijklm";
    s2 = "nopqrstuvwxyz";
    #1 s1 = "abcdefghijklmnopqrstuvwxyz";
    s2 = "";
    #1 s2 = "!";
  end
endmodule

// CHECK: {{^}}1 in si=a{{$}}
// CHECK-NEXT: {{^}}2 in hc=1{{$}}
// CHECK-NEXT: {{^}}4 in qi='{1, 2} di='{3, 4} ai='{"k":9} mi=6{{$}}
// CHECK-NEXT: {{^}}5 in si=b{{$}}
// CHECK-NEXT: {{^}}6 in hc=2{{$}}
// CHECK-NEXT: {{^}}7 in hc=-1{{$}}
// CHECK-NEXT: {{^}}8 out so=out ho=5 qo='{7, 8}{{$}}
// CHECK-NEXT: {{^}}9 in sc=abcdefghijklmnopqrstuvwxyz{{$}}
// CHECK-NEXT: {{^}}12 in sc=abcdefghijklmnopqrstuvwxyz!{{$}}
// CHECK-NOT: {{.}}

// INOUT: error: 'string' is not a valid type for a net
