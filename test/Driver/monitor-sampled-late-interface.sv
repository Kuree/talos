// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: not --status=19 %t +null 2>&1 | FileCheck %s --check-prefix=NULL
// RUN: not --status=19 %t.bc +null 2>&1 | FileCheck %s --check-prefix=NULL

// The virtual interface is used when the list runs (16.5.1, 21.2.3, 25.9).
interface Bus;
  int q[$] = '{7};
  int d[] = '{4};
  string s = "a";
endinterface

module top;
  Bus bus();
  virtual Bus v;
  initial begin
    $monitoroff;
    #1 $monitor("%0d %0d %0d %c", $time, $sampled(v.q[0]),
                $sampled(v.d[0]), $sampled(v.s[0]));
    #1 if (!$test$plusargs("null")) v = bus;
    #1 $display("start");
    $fflush();
    $monitoron;
    #1 bus.q[0] = 8;
    bus.d[0] = 5;
    bus.s[0] = "b";
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK: start
// CHECK-NEXT: 3 7 4 a
// CHECK-NEXT: 5 8 5 b
// CHECK-NOT: {{.}}
// NULL: start
// NULL-NEXT: FATAL: {{.*}}virtual interface member access used a null or invalid handle
