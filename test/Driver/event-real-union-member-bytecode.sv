// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// An event control on a real member of an untagged union detects a change of the
// value the member reads as, not one of X and Z bits that a 4-state member
// writes to the shared storage (IEEE 1800-2023 9.4.2, 6.11.2, 7.3). A real
// class property and a real expression can be waited on too.
module top;
  typedef union { logic [63:0] w; real r; shortreal s; } un;
  un u;
  un arr [2];
  class C;
    real r;
    un u;
  endclass
  C c = new;
  int i = 1;
  int members, shorts, elements, properties, reals, sums, guarded;
  initial forever @(u.r) members++;
  initial forever @(u.s) shorts++;
  initial forever @(arr[i].r) elements++;
  initial forever @(c.u.r) properties++;
  initial forever @(c.r) reals++;
  initial forever @(u.r + 1.0) sums++;
  initial forever @(c.r iff c.r > 1.5) guarded++;
  task automatic step(logic [63:0] v, real r);
    u.w = v;
    arr[1].w = v;
    c.u.w = v;
    c.r = r;
    #1 $display("%0d %0d %0d %0d %0d %0d %0d", members, shorts, elements,
                properties, reals, sums, guarded);
  endtask
  initial begin
    #1;
    // CHECK: {{^}}0 0 0 0 0 0 0{{$}}
    step('0, 0.0);
    // CHECK-NEXT: {{^}}0 0 0 0 0 0 0{{$}}
    step('x, 0.0);
    // CHECK-NEXT: {{^}}0 0 0 0 0 0 0{{$}}
    step('z, 0.0);
    // CHECK-NEXT: {{^}}1 0 1 1 1 1 0{{$}}
    step($realtobits(1.0), 1.0);
    // CHECK-NEXT: {{^}}2 0 2 2 2 2 1{{$}}
    step($realtobits(2.0), 2.0);
    // CHECK-NEXT: {{^}}2 0 2 2 2 2 1{{$}}
    step($realtobits(2.0), 2.0);
    // The low half is the shortreal 1.0.
    // CHECK-NEXT: {{^}}3 1 3 3 2 3 1{{$}}
    step(64'h4000_0000_3f80_0000, 2.0);
    // CHECK-NEXT: {{^}}4 2 4 4 3 4 1{{$}}
    step('x, 0.0);
    $finish(0);
  end
endmodule
