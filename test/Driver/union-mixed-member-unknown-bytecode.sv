// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The 2-state parts of a member of an untagged union read the X and Z bits that
// another member left as zeros, also when the member has 4-state parts (IEEE
// 1800-2023 6.11.2, 7.3): in a copy, an argument, through a ref argument and in
// a sampled value (16.5.1). They have no event while they stay zero (9.4.2).
module top;
  typedef struct { int a; logic l; } mixed_t;
  typedef union { logic [63:0] w; mixed_t m; real r; } union_t;
  union_t u;
  mixed_t copy;
  bit clock;
  int events, real_events;
  function automatic int read(mixed_t value);
    return value.a;
  endfunction
  task automatic write(ref mixed_t part);
    #1 part.a = 9;
  endtask
  always @(u.m.a) events++;
  always @(posedge u.m.a[0]) events++;
  always @(u.r) real_events++;
  assert property (@(posedge clock) u.m.a == 0 && u.r == 0.0)
    $display("sampled zero");
  initial begin
    u.w = 0;
    #1 events = 0;
    u.w = 'z;
    copy = u.m;
    // CHECK: 00000000 z 00000000
    $display("%h %b %h", copy.a, copy.l, read(u.m));
    #1 clock = 1;
    // CHECK-NEXT: sampled zero
    // CHECK-NEXT: events 0
    #1 $display("events %0d", events);
    write(u.m);
    // CHECK-NEXT: 9 zzzzzzzz00000009
    $display("%0d %h", u.m.a, u.w);
    #1 real_events = 0;
    #1 u.r = 1.5;
    #1 u.r = 2.5;
    // CHECK-NEXT: real 2
    #1 $display("real %0d", real_events);
  end
endmodule
