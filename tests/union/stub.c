union U { int i; float f; unsigned char b; };

int sum_c_union(union U u) { return u.i; }
union U make_c_union(int v) {
  union U u;
  u.i = v;
  return u;
}
