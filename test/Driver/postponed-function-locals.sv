// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 4.4.2.9, 6.21, 13.4.2, 21.2.2, 21.2.3. Each postponed
// evaluation starts from the design's current static state and shares one
// private copy across all calls within that evaluation without modifying the
// design, while a $monitor still depends on the original static storage.
// CHECK: start 2
// CHECK-NEXT: strobe 8 6 5 3 2 9 23 11
// CHECK-NEXT: monitor 8 4 1 1
// CHECK-NEXT: monitor 8 4 2 1
// CHECK-NEXT: monitor 8 4 2 2
// CHECK-NEXT: monitor 8 4 2 3
// CHECK-NEXT: monitor 12 6 2 3
// CHECK-NEXT: saved 2 0 0 1 0 1 2 7 5
module top;
  typedef struct { int a; string s; } st;
  int v = 3;

  function int accumulate(int x);
    int r;
    for (int i = 0; i < 2; ++i) r += x;
    return r;
  endfunction

  function int next();
    int n;
    n = n + 1;
    return n;
  endfunction

  function automatic int sum3();
    int s = 0;
    for (int i = 0; i < 3; ++i) s += next();
    return s;
  endfunction

  function void retain_out(input bit set, input int x, output int o);
    if (set) o = x;
  endfunction

  function automatic int check_out();
    int k;
    retain_out(1, 5, k);
    retain_out(0, 0, k);
    return k;
  endfunction

  function int last(int x, bit set);
    int keep;
    if (set) keep = x;
    return keep;
  endfunction

  function automatic int pair_last(int x);
    void'(last(x, 1));
    return last(0, 0);
  endfunction

  function int struct_local(int x);
    st r;
    logic [99:0] w;
    r.a += x;
    w = r.a;
    return w;
  endfunction

  function int bump_array(int idx);
    int a[4];
    a[idx]++;
    return a[idx];
  endfunction

  function int inc();
    int c;
    c = c + 1;
    return c;
  endfunction

  function int push_len(int x);
    int q[$];
    q.push_back(x);
    return q.size();
  endfunction

  function int bump_k();
    static int k = 7;
    k += 2;
    return k;
  endfunction

  function automatic int inspect_ref(const ref int r);
    return r;
  endfunction

  function automatic int read_const_ref();
    void'(bump_k());
    return inspect_ref(bump_k.k);
  endfunction

  function void decode_out(output int y);
    y = 23;
  endfunction

  class Reader;
    virtual function int read();
      int value;
      decode_out(value);
      return value;
    endfunction
  endclass

  function void retain_unshared(input bit set, input int x, output int o);
    if (set) o = x;
  endfunction

  function automatic int check_unshared(int x);
    int a, b;
    retain_unshared(1, x, a);
    retain_unshared(0, 0, b);
    return b;
  endfunction

  Reader reader = new;

  initial begin
    int u1, u2;
    $display("start %0d", accumulate(1));
    void'(struct_local(1));
    retain_unshared(1, 5, u1);
    $strobe("strobe %0d %0d %0d %0d %0d %0d %0d %0d",
            accumulate(v), sum3(), check_out(), struct_local(2),
            bump_array(1) + bump_array(1) - 1, read_const_ref(),
            reader.read(), check_unshared(11));
    #1 $monitor("monitor %0d %0d %0d %0d",
                accumulate(v), pair_last(v + 1), inc(), push_len(10));
    #1 void'(inc());
    #1 void'(push_len(20));
    #1 void'(push_len(30));
    #1 v = 5;
    #1 $monitoroff;
    retain_unshared(0, 0, u2);
    $display("saved %0d %0d %0d %0d %0d %0d %0d %0d %0d",
             accumulate.r, next.n, retain_out.o, struct_local.r.a,
             bump_array.a[1], inc.c, push_len.q.size(), bump_k.k, u2);
    $finish(0);
  end
endmodule
