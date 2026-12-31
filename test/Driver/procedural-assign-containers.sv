// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The function's own writes do not start another evaluation (4.9.2, 10.6).
module top;
  int q[$], k = 3, size, length;
  string s;

  function automatic int push(int i);
    q.push_back(i);
    return q.size();
  endfunction

  function automatic int append();
    s = {s, "x"};
    return s.len();
  endfunction

  initial begin
    assign size = push(k);
    force length = append();
    #1 $display("start %0d %0d %0d %s", size, q.size(), length, s);
    // CHECK: start 1 1 1 x
    k = 4;
    s = "abc";
    #1 $display("change %0d %0d %0d %s", size, q[1], length, s);
    // CHECK-NEXT: change 2 4 4 abcx
    q.push_back(7);
    #1 $display("push %0d %0d %0d", size, q[2], q[3]);
    // CHECK-NEXT: push 4 7 4
  end
endmodule
