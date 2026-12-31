// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 4.4.2.9, 6.21, 13.4.1, 13.4.2, 21.2.2, 21.2.3. Each postponed
// evaluation starts from the design's current static argument and return
// variable state and shares one private copy across all calls within that
// evaluation without modifying the design, while a $monitor still depends on
// the original static storage.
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
    for (int i = 0; i < 2; ++i) accumulate += x;
  endfunction

  function int next();
    next = next + 1;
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
    if (set) last = x;
  endfunction

  function automatic int pair_last(int x);
    void'(last(x, 1));
    return last(0, 0);
  endfunction

  function void struct_step(int x, output st r);
    automatic logic [99:0] w;
    r.a += x;
    w = r.a;
  endfunction

  function automatic int struct_local(int x);
    st r;
    struct_step(x, r);
    return r.a;
  endfunction

  function void bump_array_step(int idx, output int a[4]);
    a[idx]++;
  endfunction

  function automatic int bump_array(int idx);
    int a[4];
    bump_array_step(idx, a);
    return a[idx];
  endfunction

  function int inc();
    inc = inc + 1;
  endfunction

  function void push_len_step(int x, output int q[$]);
    q.push_back(x);
  endfunction

  function automatic int push_len(int x);
    int q[$];
    push_len_step(x, q);
    return q.size();
  endfunction

  function void bump_k_step(bit init, int val, output int k);
    if (init)
      k = val;
    else
      k += 2;
  endfunction

  function automatic int inspect_ref(const ref int r);
    return r;
  endfunction

  function automatic int read_const_ref();
    int tmp;
    bump_k_step(0, 0, tmp);
    return inspect_ref(bump_k_step.k);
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
    int u1, u2, ktmp;
    bump_k_step(1, 7, ktmp);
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
             accumulate(0), next() - 1, retain_out.o, struct_step.r.a,
             bump_array_step.a[1], inc() - 1, push_len_step.q.size(),
             bump_k_step.k, u2);
    $finish(0);
  end
endmodule
