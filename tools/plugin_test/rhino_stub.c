/* Stands in for the few functions of Rhino's geometry kernel that the solver class calls, for flat input in the
   world XY orientation. Build it before the tests: cc -shared -fPIC rhino_stub.c -o rhcommon_c.so */
#include <string.h>
typedef struct { double x, y, z; } V;
typedef struct { V o, x, y, z; } Plane;
typedef struct { double m[4][4]; } Xform;

void ON_Plane_CreateFromFrame(Plane* p, V o, V x, V y)
{
    V z = { 0, 0, 1 };
    p->o = o; p->x = x; p->y = y; p->z = z;
}

static void translation(Xform* t, double x, double y)
{
    memset(t, 0, sizeof *t);
    t->m[0][0] = t->m[1][1] = t->m[2][2] = t->m[3][3] = 1;
    t->m[0][3] = x; t->m[1][3] = y;
}

void ON_Xform_PlaneToPlane(Xform* t, const Plane* a, const Plane* b, int rotation)
{
    (void)rotation;
    translation(t, b->o.x - a->o.x, b->o.y - a->o.y);
}

int ON_Xform_Rotation(double s, double c, V axis, V center, Xform* t)
{
    (void)axis;
    translation(t, center.x - c * center.x + s * center.y, center.y - s * center.x - c * center.y);
    t->m[0][0] = c; t->m[0][1] = -s; t->m[1][0] = s; t->m[1][1] = c;
    return 1;
}
