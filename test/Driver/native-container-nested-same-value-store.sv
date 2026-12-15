// RUN: talos -O0 -Wno-multiple-always-assigns %s -o %t
// RUN: %t | FileCheck %s

// Each always_comb writes one element of a shared queue or associative array
// whose elements hold a queue or a string, and reads it back, so it watches
// the container (two blocks writing one variable need
// -Wno-multiple-always-assigns, IEEE 1800-2023 9.2.2.2). Each store copies
// the element, with a new queue or string, but storing a copy of the value an
// element already holds is no change (IEEE 1800-2023 9.4.2): the blocks
// settle instead of waking each other forever. The last block reads rq whole:
// an equal copy of an element wakes it no more, a new value does.

module native_container_nested_same_value_store;
  typedef struct {
    int q[$];
    string s;
  } s_t;
  int qq[$][$];
  int aq[int][$];
  s_t sq[$];
  int rq[$][$];
  int k, q0, q1, a0, a1, s0, s1, n, size, seen;
  string t0;

  function automatic int count(int v[$][$]);
    return v.size();
  endfunction

  always_comb begin qq[0] = '{k}; q0 = qq[0][0]; end
  always_comb begin qq[1][0] = k + 1; q1 = qq[1][0]; end
  always_comb begin aq[0] = '{k + 2}; a0 = aq[0][0]; end
  always_comb begin aq[1][0] = k + 3; a1 = aq[1][0]; end
  always_comb begin
    sq[0] = '{'{k}, $sformatf("s%0d", k)};
    s0 = sq[0].q[0];
    t0 = sq[0].s;
  end
  always_comb begin sq[1].q[0] = k + 4; s1 = sq[1].q[0]; end
  always_comb begin n++; size = count(rq); end

  initial begin
    qq = '{'{0}, '{0}};
    aq[0] = '{0};
    aq[1] = '{0};
    sq = '{'{'{0}, ""}, '{'{0}, ""}};
    rq = '{'{1}};
    #1 $display("qq=%0d,%0d aq=%0d,%0d sq=%0d,%0d,%s", q0, q1, a0, a1, s0, s1,
                t0);
    // CHECK: qq=0,1 aq=2,3 sq=0,4,s0
    k = 5;
    #1 $display("qq=%0d,%0d aq=%0d,%0d sq=%0d,%0d,%s", q0, q1, a0, a1, s0, s1,
                t0);
    // CHECK-NEXT: qq=5,6 aq=7,8 sq=5,9,s5
    seen = n;
    rq[0] = '{1};
    #1 $display("same %0d", n - seen);
    // CHECK-NEXT: same 0
    rq[0] = '{2};
    #1 $display("new %0d", n - seen);
    // CHECK-NEXT: new 1
    $finish;
  end
endmodule
