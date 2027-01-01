// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/waves.vcd
// RUN: FileCheck %s --check-prefix=SHAPE < %t/waves.vcd

// An event variable that is assigned another event and the elements of an
// event array dump as `$var event 1` (IEEE 1800-2023 21.7.2.1), never as the bits of their handles, and an event array
// dumps per element like any unpacked array. Each is marked in the time steps
// that trigger the event it refers to then (IEEE 1800-2023 21.7.2.2): after `a = b`,
// triggering a marks a and b. Assigning another event is not a trigger, but
// an event variable is marked when the event it now refers to is triggered
// in the same step. Triggering an event variable and then assigning it
// another event in one step marks the old event, which keeps the trigger (at
// #6, c and ea[0], which still refer to it), and not the variable, which now
// refers to an event not triggered in that step: the project reads which
// event a variable refers to at the end of the time step, as it reads values
// (merging affects only later triggers and waits, IEEE 1800-2023 15.5.5.1). CHECK finds
// each marker in its step and SHAPE requires exactly that many markers per
// step, as the LRM does not order the entries of one step.

module top;
  event a, b, c;
  event ea [0:1];
  initial begin
    $dumpfile("waves.vcd");
    $dumpvars(0, top);
    a = b;
    #1 -> a;
    #1 a = c;
    #1 -> c;
    #1 -> ea[1];
    #1 ea[0] = c;
    -> c;
    #1 -> a;
    a = b;
    #1 $finish;
  end
endmodule

// CHECK: $scope module top $end
// CHECK-NEXT: $var event 1 [[A:[^ ]+]] a $end
// CHECK-NEXT: $var event 1 [[B:[^ ]+]] b $end
// CHECK-NEXT: $var event 1 [[C:[^ ]+]] c $end
// CHECK-NEXT: $var event 1 [[EA0:[^ ]+]] ea[0] $end
// CHECK-NEXT: $var event 1 [[EA1:[^ ]+]] ea[1] $end
// CHECK-NEXT: $upscope $end
// CHECK: #1
// CHECK-DAG: {{^}}1[[A]]{{$}}
// CHECK-DAG: {{^}}1[[B]]{{$}}
// CHECK: #3
// CHECK-DAG: {{^}}1[[A]]{{$}}
// CHECK-DAG: {{^}}1[[C]]{{$}}
// CHECK: #4
// CHECK-NEXT: {{^}}1[[EA1]]{{$}}
// CHECK-NEXT: #5
// CHECK-DAG: {{^}}1[[A]]{{$}}
// CHECK-DAG: {{^}}1[[C]]{{$}}
// CHECK-DAG: {{^}}1[[EA0]]{{$}}
// CHECK: #6
// CHECK-DAG: {{^}}1[[C]]{{$}}
// CHECK-DAG: {{^}}1[[EA0]]{{$}}

// SHAPE: $enddefinitions $end
// SHAPE-NEXT: #0
// SHAPE-NEXT: $dumpvars
// SHAPE-NEXT: $end
// SHAPE-NEXT: #1
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: #3
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: #4
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: #5
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: #6
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NEXT: {{^1[^ ]+$}}
// SHAPE-NOT: {{.}}
