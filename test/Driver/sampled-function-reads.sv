// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The current call sees the live net and string. A call in a history
// takes both from the tick of the const ref argument (16.5.1, 16.9.3).
module top;
  bit c;
  int d = 3;
  string s = "3";
  integer a[2];
  wire integer w[2] = a;

  function automatic int read_net();
    return int'(w[1]);
  endfunction
  function automatic int f(const ref int x, input int i);
    return read_net() * 100 + s.atoi() * 10 + x + i;
  endfunction
  function automatic int identity(const ref int x);
    return x;
  endfunction

  assert property (@(posedge c) identity(d) == d) else $fatal;
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d %0d %b", $sampled(identity(d)), $sampled(f(d,i)),
               $past(f(d,i)), $changed(f(d,i)));

  initial begin
    a[1] = 3;
    #2 d = 4; s.putc(0, "4"); a[1] = 4; #0 c = 1;
    #1 c = 0;
    #1 d = 5; s.itoa(5); a[1] = 5; #0 c = 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule

// CHECK: 3 443 33 1
// CHECK-NEXT: 4 554 333 1
// CHECK-NEXT: 5 555 444 1
