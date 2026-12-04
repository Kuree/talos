// CLAUSE: Sequence expression: operations give their type and operands in the clause's order, and a sequence inst gives its decl and arguments
// SINCE: 0.3.0
// RUN: %clang -c -fPIC %S/Inputs/37.54/probe.c -I%resource_dir/include -o %t.helper0.o
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --vpi=full -O3 --execution-tier=%tier %s %t.helper0.o -o %t.exe
// RUN: %t.exe
// CHECK: top=vpiOperation intersect=1
// CHECK-NEXT: top decompile=s(a , b) intersect a ##[1 : 2] b{{$}}
// CHECK-NEXT: calls decompile=parameter_items ##1 pair(a , b){{$}}
// CHECK-NEXT: package decompile=sequences::twice(a) ##1 b[*1 : 2]{{$}}
// CHECK-NEXT: escaped decompile=\odd.pkg ::\odd.seq (a) ##1 b{{$}}
// CHECK-NEXT: colon package decompile=\odd::pkg ::edge_once(a) ##1 b{{$}}
// CHECK-NEXT: match decompile=(a , value = 11 , value += b , value++){{$}}
// CHECK-NEXT: operand0=vpiSequenceInst decl=s
// CHECK-NEXT: arg a
// CHECK-NEXT: arg b
// CHECK-NEXT: operand1=vpiOperation cycle_delay=1
// CHECK-NEXT: delay a
// CHECK-NEXT: delay b
// CHECK-NEXT: delay 1
// CHECK-NEXT: delay 2
// CHECK-NEXT: delay operands=4
// CHECK: repeat=vpiOperation consecutive=1
// CHECK-NEXT: operand a
// CHECK-NEXT: operand 3
// CHECK-NEXT: repeat operands=2
// CHECK: named kind=vpiSequenceInst decl=named_args instance=1
// CHECK-NEXT: named args=1,1,1,1 end=1
// CHECK: grouped event_or=1 members=1,1 end=1
// CHECK: unbounded decl=range_arg default=$ actual=$ end=1
// CHECK: strength kinds=1,1 strong=1 weak=0
// CHECK: top.matched_decl subject=1 operation=1
// CHECK-NEXT: item type=vpiAssignment op=vpiAssignmentOp blocking=1 local=1 rhs=11
// CHECK-NEXT: item type=vpiAssignment op=vpiAddOp blocking=1 local=1 rhs=b
// CHECK-NEXT: item type=vpiAssignment op=vpiPostIncOp blocking=1 local=1 rhs=null
// CHECK-NEXT: match count=3
// CHECK: top.first_items subject=1 operation=1
// CHECK-NEXT: item type=vpiAssignment op=vpiAssignmentOp blocking=1 local=1 rhs=12
// CHECK-NEXT: item type=vpiAssignment op=vpiPreDecOp blocking=1 local=1 rhs=null
// CHECK-NEXT: match count=2
// CHECK: top.repeat_items subject=1 operation=1
// CHECK-NEXT: item type=vpiAssignment op=vpiAssignmentOp blocking=1 local=1 rhs=13
// CHECK-NEXT: match count=1
// CHECK: top.parameter_items subject=1 operation=1
// CHECK-NEXT: item type=vpiAssignment op=vpiAssignmentOp blocking=1 local=1 rhs=14
// CHECK-NEXT: match count=1
// CHECK: compiled match subject=1
// CHECK-NEXT: subroutine match vpiTaskCall name=record_task target=1 arg=21 end=1
// CHECK-NEXT: subroutine match vpiFuncCall name=record_function target=1 arg=22 end=1
// CHECK-NEXT: subroutine match vpiSysTaskCall name=$display
// CHECK-NEXT: subroutine match end=1

// Details 1 and 3: ## with a range lists both sequences then both bounds; [*3] has one bound as its right bound equals its left.
package sequences;
  sequence twice(x);
    x ##1 x;
  endsequence
endpackage

package \odd.pkg ;
  sequence \odd.seq (x);
    x;
  endsequence
endpackage

package \odd::pkg ;
  sequence edge_once(x);
    x;
  endsequence
endpackage

module top;
  logic clk = 0, a = 1, b = 1;
  sequence s(x, y);
    x ##1 y;
  endsequence
  c_int: cover sequence (@(posedge clk) s(a, b) intersect (a ##[1:2] b));
  c_rep: cover sequence (@(posedge clk) a[*3]);
  event pulse, other;
  real measure = 1.5;
  sequence named_args(event x = pulse, y = pulse, untyped data = a,
                      real amount = measure);
    data;
  endsequence
  c_named: cover sequence (@(posedge clk) named_args(.data(b), .y(pulse)));
  c_group: cover sequence (@(posedge clk) named_args(pulse or other));
  sequence range_arg(untyped limit = $);
    a ##[1:limit] b;
  endsequence
  c_range: cover sequence (@(posedge clk) range_arg());
  p_strong: assert property (@(posedge clk) strong(s(a, b)));
  p_weak: assert property (@(posedge clk) weak(s(a, b)));
  sequence matched_decl;
    int value;
    (a, value = 11, value += b, value++);
  endsequence
  sequence first_items;
    int value;
    first_match(a, value = 12, --value);
  endsequence
  sequence repeat_items;
    int value;
    (a, value = 13)[*2];
  endsequence
  parameter bit sample_enable = 1;
  sequence parameter_items;
    int value;
    (sample_enable, value = 14);
  endsequence
  int task_value, function_value;
  task automatic record_task(input int value);
    task_value = value;
  endtask
  function automatic void record_function(input int value);
    function_value = value;
  endfunction
  c_actions: cover sequence (@(posedge clk)
      (a, record_task(21), record_function(22), $display("matched")));
  // 37.59 detail 2: an operation spells a sequence instance operand as the
  // instantiation, with its defaulted arguments (37.54 detail 1).
  sequence pair(x, y = b);
    x ##1 y;
  endsequence
  c_calls: cover sequence (@(posedge clk) parameter_items ##1 pair(a));
  // 37.59 detail 2: a package sequence keeps its scope, which names it here.
  c_package: cover sequence (@(posedge clk) sequences::twice(a) ##1 b[*1:2]);
  // An escaped identifier keeps its spelling; its '.' separates nothing.
  c_escaped: cover sequence (@(posedge clk) \odd.pkg ::\odd.seq (a) ##1 b);
  c_colon_package: cover sequence (@(posedge clk) \odd::pkg ::edge_once(a) ##1 b);
  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule
