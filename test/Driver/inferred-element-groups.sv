// RUN: talos -emit-sim -O0 %s | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Each group follows its selected positions across replacement. An event
// and an element share a computed wait (9.2.2.2.1, 11.5.3).
module top;
  int q[$]='{1,2,3};
  int m[string]='{"a":1,"long name":2,default:0};
  int left,right,maps,mixed,a,b,c,d;
  event e;
  always_comb begin a=(q[0]+q[1]); left++; end
  always_comb begin b=(q[1]+q[2]); right++; end
  always_comb begin c=(m["long name"][3:0]+m["a"]); maps++; end
  always_comb begin d=(q[0]+q[1]+e.triggered); mixed++; end
  task automatic show();
    #1 $display("%0d %0d %0d %0d",left,right,maps,mixed);
  endtask
  initial begin
    show();
    q[2]=4; m["long name"]=18; show();
    q[1]=7; q[1]=2; m["long names"]=3; show();
    ->e; m["a"]=4; show();
    q='{1,2,9}; m.delete("long name"); show();
    q[0]=3; m["long name"]=8; show();
    $finish(0);
  end
endmodule
// CHECK: 1 1 1 1
// CHECK-NEXT: 1 2 1 1
// CHECK-NEXT: 2 3 1 2
// CHECK-NEXT: 2 3 2 3
// CHECK-NEXT: 2 4 3 3
// CHECK-NEXT: 3 4 4 4
// IR: simulation.managed.watch element {{.*}} element [0, 0, 32, 1, 0, 32]
// IR: simulation.managed.watch element {{.*}} element [1, 0, 32, 2, 0, 32]
// IR: simulation.managed.watch element {{.*}} element [1, 0, 32, 97, 9, 0, 4,
// IR: simulation.managed.watch element {{.*}} element [0, 0, 32, 1, 0, 32]
