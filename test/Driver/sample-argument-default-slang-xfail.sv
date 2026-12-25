// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 19.8.1, 13.5.3: the arguments of an overridden sample method
// are searched before the enclosing scope, and a default is evaluated in the
// scope that contains the declaration, so it can name `v`. Slang v12.2 reports
// "use of undeclared identifier 'v'".
module top;
  int v = 3;
  covergroup cg with function sample(int k = v);
    coverpoint k;
  endgroup
  cg c = new;
  initial c.sample();
endmodule
