// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/waves.vcd

// IEEE 1800-2023 21.7.2.1 (lrm-2023.txt:45337, 45465-45467): $dumpvars
// declares a named event as `$var event 1` and writes a marker `1<code>` in
// each time step that triggers it. Two triggers in one step write one marker,
// a nonblocking trigger is marked in the step it executes, and an event that
// never triggers has no marker. An event is selected by level and by name
// like a variable. A trigger while dumping is off writes nothing, as no value
// change is dumped then (lrm-2023.txt:45153-45154); the event triggered after
// $dumpon is another one, so a leaked marker of the dropped trigger would
// show.
//
// Two rules are the project's reading of the LRM for events:
// - Dumping starts at the end of the time unit of $dumpvars
//   (lrm-2023.txt:45141-45142), so a trigger in that time unit is not marked.
// - No checkpoint lists an event: not the initial values, nor $dumpoff,
//   $dumpon or $dumpall. 45152-45153 and 45190 dump every selected variable
//   as x or with its value, but an event's line is a marker that it was
//   triggered (45465-45467), so such a line would report a trigger. A marker
//   of a trigger in a checkpoint's time step follows the checkpoint's $end.

module child;
  event ce;
  initial #3 -> ce;
endmodule

module top;
  event e, f, idle;
  logic flag = 0;
  child c();
  initial begin
    $dumpfile("waves.vcd");
    $dumpvars(1, top);
    $dumpvars(0, top.c.ce);
    -> f;
    #2 -> e;
    -> e;
    #3 ->> f;
    #1 flag = 1;
    #1 $dumpoff;
    #1 -> e;
    #1 $dumpon;
    -> f;
    #1 -> e;
    $dumpall;
    #1 $finish;
  end
endmodule

// CHECK: $scope module top $end
// CHECK-NEXT: $scope module c $end
// CHECK-NEXT: $var event 1 [[CE:[^ ]+]] ce $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var event 1 [[E:[^ ]+]] e $end
// CHECK-NEXT: $var event 1 [[F:[^ ]+]] f $end
// CHECK-NEXT: $var reg 1 [[FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var event 1 [[IDLE:[^ ]+]] idle $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $enddefinitions $end
// CHECK-NEXT: #0
// CHECK-NEXT: $dumpvars
// CHECK-NEXT: {{^}}0[[FLAG]]{{$}}
// CHECK-NEXT: $end
// CHECK-NEXT: #2
// CHECK-NEXT: {{^}}1[[E]]{{$}}
// CHECK-NEXT: #3
// CHECK-NEXT: {{^}}1[[CE]]{{$}}
// CHECK-NEXT: #5
// CHECK-NEXT: {{^}}1[[F]]{{$}}
// CHECK-NEXT: #6
// CHECK-NEXT: {{^}}1[[FLAG]]{{$}}
// CHECK-NEXT: #7
// CHECK-NEXT: $dumpoff
// CHECK-NEXT: {{^}}x[[FLAG]]{{$}}
// CHECK-NEXT: $end
// CHECK-NEXT: #9
// CHECK-NEXT: $dumpon
// CHECK-NEXT: {{^}}1[[FLAG]]{{$}}
// CHECK-NEXT: $end
// CHECK-NEXT: {{^}}1[[F]]{{$}}
// CHECK-NEXT: #10
// CHECK-NEXT: $dumpall
// CHECK-NEXT: {{^}}1[[FLAG]]{{$}}
// CHECK-NEXT: $end
// CHECK-NEXT: {{^}}1[[E]]{{$}}
// CHECK-NOT: {{.}}
