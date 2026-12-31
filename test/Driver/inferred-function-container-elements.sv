// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s


// always_comb watches each element of a queue, dynamic or associative array
// that a function it calls names with constant subscripts, as it does for its
// own reads (IEEE 1800-2023 9.2.2.2.1, 11.5.3). What the function reads of a
// const ref argument, it reads of the actual (13.5.2). Each block runs once at
// the start and once for each change of what it reads.

module top;
  typedef struct { int q[$]; } single_t;
  typedef struct {
    int n;
    int q[$];
    int m[string];
    single_t inner[2];
  } item_t;
  typedef struct { event first; event second; } events_t;

  int names[string];
  int wide[logic [99:0]];
  int nested[string][$];
  item_t s;
  single_t one;
  events_t events;
  bit never;
  int value;
  int runs[12];

  function automatic int name();
    return names["a"];
  endfunction
  function automatic int member();
    return s.q[0];
  endfunction
  function automatic int callsMember();
    return member() + s.m["x"];
  endfunction
  function automatic int wideKey();
    return wide[100'h1_0000_0000_0000_0000_0001];
  endfunction
  function automatic int inContainer();
    return nested["a"][1];
  endfunction
  function automatic int only();
    return one.q[0];
  endfunction
  function automatic int dead();
    if (never)
      return names["a"];
    return 0;
  endfunction
  function automatic int first(const ref int r[$]);
    return r[0];
  endfunction
  function automatic int deep(const ref item_t r);
    return first(r.inner[1].q);
  endfunction
  function automatic int passes();
    return first(s.q);
  endfunction
  function automatic bit fired(const ref events_t r);
    return r.second.triggered;
  endfunction

  always_comb begin void'(name()); runs[0]++; end
  always_comb begin void'(member()); runs[1]++; end
  always_comb begin void'(callsMember()); runs[2]++; end
  always_comb begin void'(wideKey()); runs[3]++; end
  always_comb begin void'(inContainer()); runs[4]++; end
  always_comb begin void'(only()); runs[5]++; end
  always_comb begin void'(dead()); runs[6]++; end
  always_comb begin void'(deep(s)); runs[7]++; end
  always_comb begin void'(passes()); runs[8]++; end
  always_comb begin void'(fired(events)); runs[9]++; end
  always_comb begin if (0) void'(first(s.q)); runs[10]++; end
  // The block itself.
  always_comb begin value = one.q[0]; runs[11]++; end

  initial begin
    // CHECK: start '{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}
    #1 $display("start %p", runs);
    names["b"] = 1;
    wide[1] = 1;
    s.n = 1;
    s.m["y"] = 1;
    nested["b"] = {1, 2};
    // CHECK-NEXT: others '{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}
    #1 $display("others %p", runs);
    names["a"] = 1;
    s.q = {1, 2};
    wide[100'h1_0000_0000_0000_0000_0001] = 1;
    nested["a"] = {1, 2};
    one.q.push_back(1);
    // CHECK-NEXT: made '{2, 2, 2, 2, 2, 2, 2, 1, 2, 1, 2, 2}
    #1 $display("made %p", runs);
    s.q[1] = 3;
    nested["a"][0] = 3;
    one.q.push_back(1);
    s.inner[0].q.push_back(1);
    ->events.first;
    // CHECK-NEXT: beside '{2, 2, 2, 2, 2, 2, 2, 1, 2, 1, 2, 2}
    #1 $display("beside %p", runs);
    s.m["x"] = 1;
    s.inner[1].q.push_back(1);
    ->events.second;
    // CHECK-NEXT: last '{2, 2, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2}
    #1 $display("last %p", runs);
  end
endmodule
