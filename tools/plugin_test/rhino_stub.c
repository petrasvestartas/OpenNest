/* Stands in for the few functions of Rhino's geometry kernel that the solver class calls, for flat input in the
   world XY orientation. Build it before the tests: cc -shared -fPIC rhino_stub.c -o rhcommon_c.so */
#include <math.h>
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

/* For components that are computed or read: no document, no window, nothing printed. */
unsigned int CRhinoDoc_ActiveDocId(void) { return 0; }
int CRhinoApp_IsHeadless(void) { return 1; }
long CRhinoApp_Print(void) { return 0; }
long RHC_DebugPrint(void) { return 0; }
long RHC_SetSolvingGhComponentId(void) { return 0; }
long RHC_SetEscapeKeyCallback(void) { return 0; }
long CRhMainFrame_InvokeRequired(void) { return 0; }
long ON_MeshParameters_FastRenderMesh(void) { return 0; }
long ON_MeshParameters_QualityRenderMesh(void) { return 0; }
long CRhinoObject_Geometry2(void) { return 0; }
long ONC_UnitScale(void) { return 0; }
long ON_RTree_New(void) { return 0; }
short GetAsyncKeyState(int key) { (void)key; return 0; }

/* One curve without content stands for all of them. */
static char curve[64];
void* ON_PolylineCurve_New2(void) { return curve; }
void* ON_Curve_NurbsCurve(void) { return curve; }
void* ON_Curve_DuplicateCurve(void) { return curve; }
int ON_Geometry_GetGeometryType(void) { return 2; }     /* NURBS curve */
int ON_Object_ObjectType(void) { return 1; }            /* a point: curves would be drawn as well */
int ON_Geometry_Transform(void) { return 1; }
int ON_Geometry_BoundingBox(void) { return 0; }
void ON_Object_Delete(void* p) { (void)p; }
int ON_Plane_IsValid(void) { return 1; }

int ON_3dVector_Unitize(V* v)
{
    double length = sqrt(v->x * v->x + v->y * v->y + v->z * v->z);
    if (length <= 0) return 0;
    v->x /= length; v->y /= length; v->z /= length;
    return 1;
}
