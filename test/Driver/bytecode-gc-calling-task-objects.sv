// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 8.29: an object stays alive while a variable refers to it. A
// collection that runs while a task executes keeps what the tasks that called
// it, at any depth, hold in their automatic variables.

// CHECK: bad=0 runs=24
// CHECK-NOT: {{.}}
module top;
  class Node;
    int pad[256], id;
    string name;
    function new(int id);
      this.id = id;
      name = $sformatf("node number %0d", id);
    endfunction
  endclass

  int bad = 0, runs = 0;

  task automatic allocate(int count);
    Node garbage;
    #1;
    for (int i = 0; i < count; i++) garbage = new(i);
  endtask

  task automatic inner(int id);
    Node queue[$], held = new(id);
    string text = $sformatf("inner text %0d", id);
    for (int i = 0; i < 4; i++) begin
      Node element = new(id + i);
      queue.push_back(element);
    end
    allocate(4000);
    if (held.id != id || held.name != $sformatf("node number %0d", id)) bad++;
    if (text != $sformatf("inner text %0d", id)) bad++;
    if (queue.size() != 4 || queue[3].id != id + 3) bad++;
    runs++;
  endtask

  task automatic outer(int id);
    Node held = new(id);
    string text = $sformatf("outer text %0d", id);
    inner(id + 100);
    if (held.id != id || held.name != $sformatf("node number %0d", id)) bad++;
    if (text != $sformatf("outer text %0d", id)) bad++;
    runs++;
  endtask

  initial begin
    for (int i = 0; i < 12; i++) outer(i);
    $display("bad=%0d runs=%0d", bad, runs);
    $finish(0);
  end
endmodule
