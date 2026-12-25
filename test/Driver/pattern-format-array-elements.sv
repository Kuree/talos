// IEEE 1800-2023 21.2.1.6: %p prints the elements of a container that are
// unpacked arrays value by value, with any index type and any kind of value,
// also where the format is only known at run time (21.3.3).
// RUN: talos -O1 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s
interface bus;
endinterface
module top;
  int any[*][2];
  int named[string][3];
  typedef bit [1:0] pair[2];
  int keyed[pair];
  string names[$][2] = '{'{"red", "a\"b"}};
  semaphore locks[][1];
  semaphore plain[$];
  mailbox #(int) boxes[int][1];
  real ratios[$][2] = '{'{0.5, 2}};
  logic [3:0] bits[string][2];
  int lists[][2][$];
  class node;
  endclass
  node no_node;
  process no_process, tasks[$], pairs[$][2];
  virtual bus buses[$][2];
  covergroup cover_nothing;
  endgroup
  cover_nothing no_cover, covers[$][1];
  int by_node[node][2], by_process[process][2];
  typedef enum byte {ON = 65, OFF = 66} state;
  state states[*][2];
  state signed_states[*][1];
  process here, signed_tasks[*][1];
  mailbox #(process) opaque[$], boxed;
  mailbox #(process) opaque_pairs[$][2];
  semaphore gate, by_task[process];
  typedef struct {semaphore gate; int size;} guarded;
  guarded guards[$];
  struct {string name; int size;} record = '{"a\"b\\", 3};
  string format;
  initial begin
    any[7] = '{3, -4};
    // CHECK: '{7:'{3, -4}}
    $display("%p", any);
    named["k"] = '{1, 2, 3};
    // CHECK-NEXT: '{"k":'{1, 2, 3}}
    $display("%p", named);
    keyed['{2'd1, 2'd3}] = 9;
    // CHECK-NEXT: '{'{1, 3}:9}
    $display("%p", keyed);
    // CHECK-NEXT: '{'{"red", "a\"b"}}
    $display("%p", names);
    format = "%p";
    // CHECK-NEXT: '{'{"red", "a\"b"}}
    $display("%s", $sformatf(format, names));
    // CHECK-NEXT: '{}
    $display("%p", locks);
    locks = new[1];
    // CHECK-NEXT: '{'{null}}
    $display("%p", locks);
    plain.push_back(null);
    // CHECK-NEXT: '{null}
    $display("%p", plain);
    boxes[2] = '{null};
    // CHECK-NEXT: '{2:'{null}}
    $display("%p", boxes);
    // A real prints as it does without a format, so that close values differ.
    // CHECK-NEXT: '{'{0.500000, 2.000000}}
    $display("%p", ratios);
    ratios[0] = '{1234567, 1234568};
    // CHECK-NEXT: '{'{1234567.000000, 1234568.000000}} 1234567.000000
    $display("%p %p", ratios, ratios[0][0]);
    bits["x"] = '{4'bx, 4'd5};
    // CHECK-NEXT: '{"x":'{x, 5}}
    $display("%p", bits);
    lists = new[1];
    lists[0][1] = '{8, 9};
    // CHECK-NEXT: '{'{'{}, '{8, 9}}}
    $display("%p", lists);
    // Any null handle prints as null, also as an index (7.8.3, 9.7, 25.9).
    tasks = '{null};
    pairs = '{'{null, null}};
    buses = '{'{null, null}};
    by_node[no_node] = '{1, 2};
    by_process[no_process] = '{1, 2};
    // CHECK-NEXT: '{null} '{'{null, null}} '{'{null, null}}
    $display("%p %p %p", tasks, pairs, buses);
    covers = '{'{null}};
    // CHECK-NEXT: null '{'{null}}
    $display("%p %p", no_cover, covers);
    // CHECK-NEXT: '{null:'{1, 2}} '{null:'{1, 2}}
    $display("%p %p", by_node, by_process);
    // CHECK-NEXT: '{'{null, null}} '{null:'{1, 2}}
    $display("%s %s", $sformatf(format, pairs), $sformatf(format, by_node));
    // Enum names beside a wildcard index (7.8.1).
    states[5] = '{ON, OFF};
    states[41'h10000000000] = '{OFF, ON};
    // CHECK-NEXT: '{5:'{ON, OFF}, 1099511627776:'{OFF, ON}}
    $display("%p", states);
    // CHECK-NEXT: '{5:'{ON, OFF}, 1099511627776:'{OFF, ON}}
    $display("%s", $sformatf(format, states));
    // A string in a structure is a string literal as well.
    // CHECK-NEXT: '{name:"a\"b\\", size:3}
    $display("%p", record);
    // An index of a wildcard type is unsigned, also as a label (7.8.1).
    signed_states[8'shff] = '{ON};
    signed_states[32'shffffffff] = '{OFF};
    // CHECK-NEXT: '{255:'{ON}, 4294967295:'{OFF}}
    $display("%p", signed_states);
    // CHECK-NEXT: '{255:'{ON}, 4294967295:'{OFF}}
    $display("%s", $sformatf(format, signed_states));
    here = process::self();
    signed_tasks[8'shff] = '{here};
    signed_tasks[32'shffffffff] = '{null};
    // CHECK-NEXT: '{255:'{process@{{[0-9]+}}}, 4294967295:'{null}}
    $display("%p", signed_tasks);
    // A mailbox or semaphore is a handle, whatever its messages are (15.3,
    // 15.4).
    opaque.push_back(null);
    // CHECK-NEXT: null '{null} '{null}
    $display("%p %p %s", boxed, opaque, $sformatf(format, opaque));
    boxed = new;
    opaque_pairs = '{'{null, boxed}};
    // CHECK-NEXT: <object> '{'{null, <object>}}
    $display("%p %p", boxed, opaque_pairs);
    by_task[here] = null;
    // CHECK-NEXT: null '{process@{{[0-9]+}}:null}
    $display("%p %p", gate, by_task);
    gate = new(1);
    guards = '{'{null, 1}, '{gate, 2}};
    // CHECK-NEXT: '{'{gate:null, size:1}, '{gate:<object>, size:2}}
    $display("%p", guards);
    // CHECK-NEXT: <object> '{'{gate:null, size:1}, '{gate:<object>, size:2}}
    $display("%s %s", $sformatf(format, gate), $sformatf(format, guards));
  end
endmodule
