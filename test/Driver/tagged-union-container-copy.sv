// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

module top;
  typedef int queue_t[$];
  typedef logic [136:0] dynamic_t[];
  typedef bit [78:0] assoc_t[int];
  typedef union tagged {
    queue_t Q;
    dynamic_t D;
    assoc_t A;
    real R;
  } value_t;
  typedef struct { value_t v[1]; } record_t;
  record_t s, t;
  value_t x, y, q[$], d[], a[int];
  queue_t row = {1};
  dynamic_t data = '{2};
  assoc_t map;

  function automatic value_t edited(value_t arg);
    arg.Q[0] = 3;
    return arg;
  endfunction

  initial begin
    x = tagged Q row;
    y = edited(x);
    s.v[0] = x;
    t = s;
    t.v[0].Q[0] = 4;
    q.push_back(x);
    d = '{x};
    a[0] = x;
    x.Q[0] = 5;
    #1;
    // CHECK: 1 5 3 1 4 1 1 1
    $display("%0d %0d %0d %0d %0d %0d %0d %0d", row[0], x.Q[0],
             y.Q[0], s.v[0].Q[0], t.v[0].Q[0],
             q[0].Q[0], d[0].Q[0], a[0].Q[0]);
    x = tagged D data;
    y = x;
    y.D[0] = 6;
    // CHECK: 2 2 6
    $display("%0d %0d %0d", data[0], x.D[0], y.D[0]);
    map[0] = 7;
    x = tagged A map;
    y = x;
    y.A[0] = 8;
    // CHECK: 7 7 8
    $display("%0d %0d %0d", map[0], x.A[0], y.A[0]);
    x = tagged R (-0.0);
    y = x;
    // CHECK: 8000000000000000
    $display("%h", $realtobits(y.R));
  end
endmodule
