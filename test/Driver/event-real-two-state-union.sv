// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A real member of a union whose members are all 2-state changes as a number,
// like any other real: writing -0.0 over 0.0 is no event of @(u.r), but it is
// one of @(u.w), which names the same bits (IEEE 1800-2023 9.4.2, 7.3).
interface bus;
  union { bit [63:0] w; real r; } u;
endinterface
module top;
  typedef union { bit [63:0] w; real r; } un;
  un u, arr[2];
  union { struct { bit [7:0] k; real r; } st; bit [127:0] all; } deep;
  class C;
    un u;
  endclass
  C c = new;
  bus b();
  virtual bus v = b;
  int n[7], x;
  initial forever @(u.r) n[0]++;
  initial forever @(arr[1].r) n[1]++;
  initial forever @(deep.st.r) n[2]++;
  initial forever @(c.u.r) n[3]++;
  initial forever @(v.u.r) n[4]++;
  initial forever @(x or u.r) n[5]++;
  initial forever @(u.w) n[6]++;
  task automatic step(real r);
    u.r = r;
    arr[1].r = r;
    deep.st.r = r;
    c.u.r = r;
    b.u.r = r;
    #1 $display("%p", n);
  endtask
  initial begin
    #1;
    // CHECK: '{0, 0, 0, 0, 0, 0, 0}
    step(0.0);
    // CHECK-NEXT: '{0, 0, 0, 0, 0, 0, 1}
    step(-0.0);
    // CHECK-NEXT: '{1, 1, 1, 1, 1, 1, 2}
    step(1.5);
    // CHECK-NEXT: '{1, 1, 1, 1, 1, 1, 2}
    step(1.5);
    // CHECK-NEXT: '{2, 2, 2, 2, 2, 2, 3}
    step(-0.0);
    // CHECK-NEXT: '{2, 2, 2, 2, 2, 2, 4}
    step(0.0);
    u.w = $realtobits(2.5);
    // CHECK-NEXT: '{3, 2, 2, 2, 2, 3, 5}
    #1 $display("%p", n);
    $finish(0);
  end
endmodule
