// RUN: talos -O0 %s -o %t.o0 && not --status=19 %t.o0 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && not --status=19 %t.o3 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && not --status=19 %t.two 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && not --status=19 %t.gen 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && not --status=19 %t.bc 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && not --status=19 %t.chk 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR

// 5.7.1, 6.16.2, 6.16.3, 6.16.8, 7.4.5, 7.8.4, 7.8.5, 7.10.2, 10-1, 11.4.14.4,
// 11.5.1, 18.5.11, 21.3.3. Unified index and associative key evaluation. An x
// or z in an index of a constraint is an error (18.3), so the runs end with 19.
module top;
  typedef struct { logic [4:0] a; int b; } S;
  typedef union { logic [79:0] a, b; } U;
  class Box; int x; endclass

  string s = "AB";
  int q[$] = '{3, 5}, q2[$] = '{3, 5};
  logic [64:0] hi = 65'hx0000000000000001;
  int h_s[S];
  int h_u[U];
  bit h_fmt[int];
  int fmt_hits;
  string fmt = "%b";

  bit [1:0] p = 2'b11;
  int a[2] = '{3, 5};
  byte unsigned sa[2] = '{3, 5}, sq[$] = '{3, 5}, sd[] = '{3, 5};
  logic [3:0] sk = 4'b0x01;
  int scalls;

  function automatic logic [3:0] bad_net();
    $write("BAD");
    return 4'b0x01;
  endfunction
  function automatic int good_net();
    return 1;
  endfunction
  tri1 [3:0] na, nc;
  assign na[bad_net()] = 1'b0;
  assign nc[good_net()] = 1'b0;

  function automatic bit get_lit(); return p[1'bz]; endfunction
  function automatic logic [3:0] ix_call(); return 4'b0x01; endfunction
  function automatic int get_a_lit(); return a[4'b0x01]; endfunction
  function automatic int get_a_call(); return a[ix_call()]; endfunction
  function automatic logic [3:0] fmt_ix(); fmt_hits++; return fmt_hits[0]; endfunction
  function automatic logic [3:0] stream_ix(); scalls++; return sk; endfunction

  Box bdef = new, bone = new;
  Box hb[int];
  logic [3:0] rk = 4'b0x01;
  int ra, rf;
  function automatic int rget(); return hb[rk].x; endfunction

  U uk, ugood;
  int t, ok;
  byte unsigned px, py, pz;

  initial begin
    // High X bit above bit 31 invalidates string/queue indices; explicit int' clears it.
    $display("hi %0d %0d %0d %0d", s[hi], s.getc(hi), s[65'hz0000000000000001], s.getc(int'(65'hx0000000000000001)));

    // Unbased '1 fills 32-bit integer (-1) for queue and string methods; sized 1'b1 is 1.
    q.delete('1);
    q.insert('1, 9);
    q2.delete(1'b1);
    q2.insert(1'b1, 9);
    $display("fill %0d %p %p", s['1], q, q2);

    // Composite constant pattern and runtime untagged union keys.
    h_s['{1, 2}] = 7;
    ugood.a = 1;
    uk.a = 1;
    uk.a[79] = 1'bx;
    h_u[ugood] = 8;
    h_s.delete('{5'b0z001, 2});
    h_u.delete(uk);
    $display("comp %0d %0d %0d %0d", h_s['{5'b0z001, 2}], h_s.num(), h_u[uk], h_u.num());

    // Concatenation of constant Z stays invalid in both modes.
    $display("cat %b %0d %0d", p[{1'bz, 1'b1}], a[{1'bz, 1'b1}], s.getc({1'bz, 1'b1}));

    // Inlined constraint functions preserve literal X/Z while calls project in --two-state.
    t = 99; ok = std::randomize(t) with { t == get_lit(); }; $display("rf1 %0d %0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == get_a_lit(); }; $display("rf2 %0d %0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == a[ix_call()]; }; $display("rf3 %0d %0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == get_a_call(); }; $display("rf4 %0d %0d", ok, t);

    // Runtime format evaluates associative index exactly once.
    h_fmt[0] = 0; h_fmt[1] = 1;
    $display("fmt %s %0d", $sformatf(fmt, h_fmt[fmt_ix()]), fmt_hits);

    // Streaming with checks X/Z before pack and unpack.
    px = {>>{sa with [stream_ix()]}};
    py = {>>{sq with [stream_ix()]}};
    pz = {>>{sd with [stream_ix()]}};
    {>>{sa with [stream_ix()]}} = 8'd9;
    {>>{sq with [4'b0x01]}} = 8'd9;
    {>>{sd with [4'b0x01]}} = 8'd9;
    $display("stm %0d %0d %0d %p %p %p %0d", px, py, pz, sa, sq, sd, scalls);

    // Procedural assign/force rebind associative default on invalid key.
    bdef.x = 10; bone.x = 20;
    hb = '{1: bone, default: bdef};
    assign ra = rget();
    force rf = rget();
    #1 bdef.x = 11;
    #1 $display("reb %0d %0d %0d", rget(), ra, rf);

    // Mandatory elaboration net target never runs bad_net() or drives na[1].
    $display("net %b %b", na, nc);
  end
endmodule
// FOUR: hi 0 0 0 66
// TWO:  hi 66 66 0 66
// CHECK-NEXT: fill 0 '{3, 5} '{3, 9}
// FOUR-NEXT: comp 0 1 0 1
// TWO-NEXT:  comp 0 1 0 0
// CHECK-NEXT: cat 0 0 0
// CHECK-NEXT: rf1 1 0
// CHECK-NEXT: rf2 0 99
// FOUR-NEXT: rf3 0 99
// TWO-NEXT:  rf3 1 5
// FOUR-NEXT: rf4 0 99
// TWO-NEXT:  rf4 1 5
// CHECK-NEXT: fmt 1 1
// FOUR-NEXT: stm 0 0 0 '{3, 5} '{3, 5} '{3, 5} 4
// TWO-NEXT:  stm 5 5 5 '{3, 9} '{3, 5} '{3, 5} 4
// FOUR-NEXT: reb 11 11 11
// TWO-NEXT:  reb 20 20 20
// CHECK-NEXT: net 1111 1101
