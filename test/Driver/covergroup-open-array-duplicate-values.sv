// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 19.5.1: an open array has a separate bin for each value, so
// a value that several ranges list has one bin. Only a fixed number of bins
// retains duplicate values. That holds for those that a with clause leaves too
// (19.5.1.1).
module covergroup_open_array_duplicate_values;
  bit [2:0] x;
  bit signed [2:0] s;
  bit y;
  int hit, total;

  covergroup cg;
    option.per_instance = 1;
    a: coverpoint x { bins b[] = {[1:3], 1, [2:4]}; }
    n: coverpoint s { bins b[] = {[-2:0], -1}; }
    w: coverpoint x { wildcard bins b[] = {3'b0?1, 3'b00?}; }
    f: coverpoint x { bins b[4] = {[1:3], 1}; }
    e: coverpoint x { bins b[] = {[0:3], [2:5]} with (item % 2 == 1); }
    h: coverpoint x { bins b[4] = {[0:3], [2:5]} with (item % 2 == 1); }
    z: coverpoint y { bins b = {0}; }
    az: cross a, z;
    nz: cross n, z;
    fz: cross f, z;
    ez: cross e, z;
    hz: cross h, z;
  endgroup
  cg c = new;

  initial begin
    x = 1;
    s = -1;
    c.sample();
    void'(c.a.get_inst_coverage(hit, total));
    $display("a %0d/%0d", hit, total);
    void'(c.n.get_inst_coverage(hit, total));
    $display("n %0d/%0d", hit, total);
    void'(c.w.get_inst_coverage(hit, total));
    $display("w %0d/%0d", hit, total);
    void'(c.f.get_inst_coverage(hit, total));
    $display("f %0d/%0d", hit, total);
    void'(c.az.get_inst_coverage(hit, total));
    $display("az %0d/%0d", hit, total);
    void'(c.nz.get_inst_coverage(hit, total));
    $display("nz %0d/%0d", hit, total);
    void'(c.fz.get_inst_coverage(hit, total));
    $display("fz %0d/%0d", hit, total);
    void'(c.e.get_inst_coverage(hit, total));
    $display("e %0d/%0d", hit, total);
    void'(c.h.get_inst_coverage(hit, total));
    $display("h %0d/%0d", hit, total);
    void'(c.ez.get_inst_coverage(hit, total));
    $display("ez %0d/%0d", hit, total);
    void'(c.hz.get_inst_coverage(hit, total));
    $display("hz %0d/%0d", hit, total);
  end
endmodule

// CHECK: a 1/4
// CHECK: n 1/3
// CHECK: w 1/3
// CHECK: f 2/4
// CHECK: az 1/4
// CHECK: nz 1/3
// CHECK: fz 2/4
// CHECK: e 1/3
// CHECK: h 1/4
// CHECK: ez 1/3
// CHECK: hz 1/4
