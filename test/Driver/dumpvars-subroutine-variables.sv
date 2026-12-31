// RUN: rm -rf %t && mkdir -p %t
// RUN: cd %t && talos -O0 %s -o %t/o0 && ./o0 && FileCheck %s --input-file=%t/out.vcd
// RUN: cd %t && talos -O3 %s -o %t/o3 && ./o3 && FileCheck %s --input-file=%t/out.vcd
// RUN: cd %t && talos -O3 --execution-tier=bytecode %s -o %t/bc && ./bc && FileCheck %s --input-file=%t/out.vcd

// A dump shows each value of the variables of a static subroutine (21.7.1.2),
// also when nothing reads them. An argument or return variable that the
// subroutine keeps in a private copy is left out: its value is not known. A return statement with a
// value changes the return variable (13.4.1).
// CHECK-NOT: f.s
// CHECK-NOT: f.f
// CHECK: $var {{.*}} [[SUM:[^ ]+]] f.sum
// CHECK: $var {{.*}} [[KEEP:[^ ]+]] keep.keep
// CHECK: $var {{.*}} [[OVER:[^ ]+]] over.over
// CHECK: $var {{.*}} [[O:[^ ]+]] t.o
// CHECK: #2
// CHECK-DAG: b1010 [[SUM]]
// CHECK-DAG: b1100 [[KEEP]]
// CHECK-DAG: b11110 [[OVER]]
// CHECK-DAG: b10100 [[O]]
// CHECK: #4
// CHECK-DAG: b10101 [[SUM]]
// CHECK-DAG: b1101 [[KEEP]]
// CHECK-DAG: b100001 [[OVER]]
// CHECK-DAG: b10101 [[O]]
module top;
  int r;
  function int f(input int s);
    int sum;
    sum += s;
    return s + 1;
  endfunction
  function int keep(input int a);
    keep = a + 2;
  endfunction
  function int over(input int a);
    over = a;
    return 3 * a;
  endfunction
  task t(input int i, output int o);
    o = i + 10;
  endtask
  initial begin
    $dumpfile("out.vcd");
    $dumpvars;
    for (int i = 10; i < 12; i++) begin
      #2 r = f(i) + keep(i) + over(i);
      t(i, r);
    end
    #1 $finish;
  end
endmodule
