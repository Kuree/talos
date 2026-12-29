// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// Each read warns once across keys, calls and instances. Two reads on
// the same line are separate places (7.8.6).
module reader;
  int data[int];
  function automatic int get(int k);
    return data[k] + data[k+1];
  endfunction
endmodule

module top;
  reader a(), b();
  initial begin
    a.data[1] = 7;
    a.data[2] = 2;
    $display("hit %0d", a.get(1));
    for (int i = 3; i < 6; ++i)
      $display("miss %0d %0d", a.get(i), b.get(i));
  end
  // WARN-COUNT-2: warning: {{.*}}associative-warning-sites.sv:9: reading nonexistent associative array entry
  // CHECK: hit 9
  // CHECK-COUNT-3: miss 0 0
endmodule
