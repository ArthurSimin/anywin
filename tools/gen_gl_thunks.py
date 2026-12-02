#!/usr/bin/env python3
"""Generates runtime/opengl32_thunks.c: ms_abi -> SysV thunks for the OpenGL functions handed to PE code.

Prototypes come from /usr/include/GL/glext.h and glcorearb.h (everything up to GL 4.6 + extensions) and the
MinGW GL 1.1 gl.h (the functions opengl32.dll itself exports).  Usage: tools/gen_gl_thunks.py [out.c]
"""
import re, sys, os

INC = "/usr/include/GL"
MINGW = "/usr/x86_64-w64-mingw32/include/GL/gl.h"
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "runtime", "opengl32_thunks.c")

# functions opengl32.dll exports (GL 1.1 + a few ancient EXT ones that have prototypes in the headers)
EXPORTS_11 = """glAccum glAlphaFunc glAreTexturesResident glArrayElement glBegin glBindTexture glBitmap glBlendFunc
glCallList glCallLists glClear glClearAccum glClearColor glClearDepth glClearIndex glClearStencil glClipPlane
glColor3b glColor3bv glColor3d glColor3dv glColor3f glColor3fv glColor3i glColor3iv glColor3s glColor3sv
glColor3ub glColor3ubv glColor3ui glColor3uiv glColor3us glColor3usv glColor4b glColor4bv glColor4d glColor4dv
glColor4f glColor4fv glColor4i glColor4iv glColor4s glColor4sv glColor4ub glColor4ubv glColor4ui glColor4uiv
glColor4us glColor4usv glColorMask glColorMaterial glColorPointer glCopyPixels glCopyTexImage1D glCopyTexImage2D
glCopyTexSubImage1D glCopyTexSubImage2D glCullFace glDeleteLists glDeleteTextures glDepthFunc glDepthMask
glDepthRange glDisable glDisableClientState glDrawArrays glDrawBuffer glDrawElements glDrawPixels glEdgeFlag
glEdgeFlagPointer glEdgeFlagv glEnable glEnableClientState glEnd glEndList glEvalCoord1d glEvalCoord1dv
glEvalCoord1f glEvalCoord1fv glEvalCoord2d glEvalCoord2dv glEvalCoord2f glEvalCoord2fv glEvalMesh1 glEvalMesh2
glEvalPoint1 glEvalPoint2 glFeedbackBuffer glFinish glFlush glFogf glFogfv glFogi glFogiv glFrontFace glFrustum
glGenLists glGenTextures glGetBooleanv glGetClipPlane glGetDoublev glGetError glGetFloatv glGetIntegerv
glGetLightfv glGetLightiv glGetMapdv glGetMapfv glGetMapiv glGetMaterialfv glGetMaterialiv glGetPixelMapfv
glGetPixelMapuiv glGetPixelMapusv glGetPointerv glGetPolygonStipple glGetString glGetTexEnvfv glGetTexEnviv
glGetTexGendv glGetTexGenfv glGetTexGeniv glGetTexImage glGetTexLevelParameterfv glGetTexLevelParameteriv
glGetTexParameterfv glGetTexParameteriv glHint glIndexMask glIndexPointer glIndexd glIndexdv glIndexf glIndexfv
glIndexi glIndexiv glIndexs glIndexsv glIndexub glIndexubv glInitNames glInterleavedArrays glIsEnabled glIsList
glIsTexture glLightModelf glLightModelfv glLightModeli glLightModeliv glLightf glLightfv glLighti glLightiv
glLineStipple glLineWidth glListBase glLoadIdentity glLoadMatrixd glLoadMatrixf glLoadName glLogicOp glMap1d
glMap1f glMap2d glMap2f glMapGrid1d glMapGrid1f glMapGrid2d glMapGrid2f glMaterialf glMaterialfv glMateriali
glMaterialiv glMatrixMode glMultMatrixd glMultMatrixf glNewList glNormal3b glNormal3bv glNormal3d glNormal3dv
glNormal3f glNormal3fv glNormal3i glNormal3iv glNormal3s glNormal3sv glNormalPointer glOrtho glPassThrough
glPixelMapfv glPixelMapuiv glPixelMapusv glPixelStoref glPixelStorei glPixelTransferf glPixelTransferi
glPixelZoom glPointSize glPolygonMode glPolygonOffset glPolygonStipple glPopAttrib glPopClientAttrib
glPopMatrix glPopName glPrioritizeTextures glPushAttrib glPushClientAttrib glPushMatrix glPushName glRasterPos2d
glRasterPos2dv glRasterPos2f glRasterPos2fv glRasterPos2i glRasterPos2iv glRasterPos2s glRasterPos2sv
glRasterPos3d glRasterPos3dv glRasterPos3f glRasterPos3fv glRasterPos3i glRasterPos3iv glRasterPos3s
glRasterPos3sv glRasterPos4d glRasterPos4dv glRasterPos4f glRasterPos4fv glRasterPos4i glRasterPos4iv
glRasterPos4s glRasterPos4sv glReadBuffer glReadPixels glRectd glRectdv glRectf glRectfv glRecti glRectiv
glRects glRectsv glRenderMode glRotated glRotatef glScaled glScalef glScissor glSelectBuffer glShadeModel
glStencilFunc glStencilMask glStencilOp glTexCoord1d glTexCoord1dv glTexCoord1f glTexCoord1fv glTexCoord1i
glTexCoord1iv glTexCoord1s glTexCoord1sv glTexCoord2d glTexCoord2dv glTexCoord2f glTexCoord2fv glTexCoord2i
glTexCoord2iv glTexCoord2s glTexCoord2sv glTexCoord3d glTexCoord3dv glTexCoord3f glTexCoord3fv glTexCoord3i
glTexCoord3iv glTexCoord3s glTexCoord3sv glTexCoord4d glTexCoord4dv glTexCoord4f glTexCoord4fv glTexCoord4i
glTexCoord4iv glTexCoord4s glTexCoord4sv glTexCoordPointer glTexEnvf glTexEnvfv glTexEnvi glTexEnviv glTexGend
glTexGendv glTexGenf glTexGenfv glTexGeni glTexGeniv glTexImage1D glTexImage2D glTexParameterf glTexParameterfv
glTexParameteri glTexParameteriv glTexSubImage1D glTexSubImage2D glTranslated glTranslatef glVertex2d
glVertex2dv glVertex2f glVertex2fv glVertex2i glVertex2iv glVertex2s glVertex2sv glVertex3d glVertex3dv
glVertex3f glVertex3fv glVertex3i glVertex3iv glVertex3s glVertex3sv glVertex4d glVertex4dv glVertex4f
glVertex4fv glVertex4i glVertex4iv glVertex4s glVertex4sv glVertexPointer glViewport""".split()

# callback-taking functions: written by hand in opengl32.c (SysV trampolines around the ms_abi callback)
CUSTOM = ["glDebugMessageCallback", "glDebugMessageCallbackARB", "glDebugMessageCallbackKHR",
          "glDebugMessageCallbackAMD", "glGetPointerv", "glGetPointervEXT", "glGetPointervKHR"]

TYPEDEFS = """typedef unsigned int GLenum, GLbitfield, GLuint, GLhandleARB, GLenumARB;
typedef unsigned char GLboolean, GLubyte;
typedef signed char GLbyte;
typedef short GLshort;
typedef unsigned short GLushort, GLhalf, GLhalfARB, GLhalfNV;
typedef int GLint, GLsizei, GLfixed, GLclampx;
typedef float GLfloat, GLclampf;
typedef double GLdouble, GLclampd;
typedef char GLchar, GLcharARB;
typedef void GLvoid;
typedef long GLintptr, GLsizeiptr, GLintptrARB, GLsizeiptrARB;
typedef int64_t GLint64, GLint64EXT;
typedef uint64_t GLuint64, GLuint64EXT;
typedef struct __GLsync *GLsync;
typedef intptr_t GLvdpauSurfaceNV;
typedef void *GLeglImageOES, *GLeglClientBufferEXT;
struct _cl_context;
struct _cl_event;
typedef int GLDEBUGPROC_UNUSED;"""

BASE = {"void", "const", "unsigned", "signed", "char", "short", "int", "long", "float", "double", "int64_t",
        "uint64_t", "intptr_t", "struct", "_cl_context", "_cl_event"}

def strip_comments(t):
    t = re.sub(r"/\*.*?\*/", " ", t, flags=re.S)
    return re.sub(r"//[^\n]*", " ", t)

PROTO = re.compile(r"(?:GLAPI|WINGDIAPI)\s+([^;()]*?)\s*(?:GLAPIENTRY|APIENTRY)\s+(gl\w+)\s*\(([^;]*?)\)\s*;", re.S)

def parse(path):
    out = {}
    t = strip_comments(open(path).read())
    for m in PROTO.finditer(t):
        ret, name, args = m.group(1).strip(), m.group(2), re.sub(r"\s+", " ", m.group(3)).strip()
        ret = re.sub(r"\s+", " ", ret)
        ps = []
        if args and args != "void":
            for a in args.split(","):
                a = a.strip()
                mm = re.match(r"^(.*?[\s*])(\w+)((?:\[[^\]]*\])*)$", a)
                if not mm:
                    sys.exit("cannot parse parameter %r of %s" % (a, name))
                ty, nm, arr = mm.group(1).strip(), mm.group(2), mm.group(3)
                if arr:
                    ty += " *"
                if nm == "void":
                    sys.exit("bad param %r of %s" % (a, name))
                ps.append((ty, nm))
        out[name] = (ret, ps)
    return out

def ok_type(ty):
    toks = re.findall(r"[A-Za-z_]\w*", ty)
    for t in toks:
        if t in BASE or re.fullmatch(r"GL\w+", t) and t not in ("GLDEBUGPROC",) and not t.endswith("PROC") and \
                not re.search(r"PROC(ARB|KHR|AMD|NV)?$", t):
            continue
        return False
    return True

def main():
    protos = {}
    for f in (MINGW, INC + "/glcorearb.h", INC + "/glext.h"):
        for k, v in parse(f).items():
            protos.setdefault(k, v)
    # fix up types: the headers' own spellings are accepted when typedef'd above
    skipped = []
    ents = {}
    for name, (ret, ps) in protos.items():
        if name in CUSTOM:
            ents[name] = None
            continue
        if not ok_type(ret) or any(not ok_type(t) for t, _ in ps):
            skipped.append(name)
            continue
        ents[name] = (ret, ps)
    for n in CUSTOM:
        ents[n] = None
    names = sorted(ents)
    exp = set(EXPORTS_11)
    missing = [n for n in EXPORTS_11 if n not in ents]
    L = []
    w = L.append
    w("/* GENERATED by tools/gen_gl_thunks.py from the GL headers: do not edit.\n"
      " * One ms_abi thunk per OpenGL function.  The real (SysV) libGL function is resolved lazily through\n"
      " * glXGetProcAddressARB by gl_resolve() (opengl32.c).  GL 1.1 functions are also exported from the\n"
      " * opengl32 namespace; %d functions, %d exported, %d hand-written in opengl32.c. */" %
      (len(names), len(exp & set(names)), len(CUSTOM)))
    w('#include "aw.h"\n')
    w(TYPEDEFS + "\n")
    w("typedef struct { const char *name; void *thunk; } gl_ent;")
    w("void *gl_resolve(int idx);")
    w("void *gl_ptr[%d];" % len(names))
    w("const int gl_nents = %d;\n" % len(names))
    for n in CUSTOM:
        w("extern char c_%s[];" % n)
    w("")
    for i, n in enumerate(names):
        e = ents[n]
        if e is None:
            continue
        ret, ps = e
        pl = ", ".join("%s %s" % (t, nm) for t, nm in ps) or "void"
        al = ", ".join(nm for _, nm in ps)
        tl = ", ".join(t for t, _ in ps) or "void"
        void = ret.strip() == "void"
        body = "{ %s (*aw_fn_)(%s) = gl_ptr[%d]; if (!aw_fn_ && !(aw_fn_ = gl_resolve(%d))) return%s; %saw_fn_(%s); }" % (
            ret, tl, i, i, "" if void else " (%s)0" % ret, "" if void else "return ", al)
        if n in exp:
            w("%s WINAPI __aw_opengl32_%s(%s);" % (ret, n, pl))
            w("AW_EXPORT_ENTRY(opengl32, \"%s\", __aw_opengl32_%s)" % (n, n))
            w("%s WINAPI __aw_opengl32_%s(%s) %s" % (ret, n, pl, body))
        else:
            w("static %s WINAPI t_%s(%s) %s" % (ret, n, pl, body))
    w("\nconst gl_ent gl_table[%d] = {" % len(names))
    for n in names:
        if ents[n] is None:
            w('    {"%s", c_%s},' % (n, n))
        elif n in exp:
            w('    {"%s", (void *)__aw_opengl32_%s},' % (n, n))
        else:
            w('    {"%s", (void *)t_%s},' % (n, n))
    w("};")
    open(OUT, "w").write("\n".join(L) + "\n")
    sys.stderr.write("%d thunks, %d exports, skipped %d (%s)\n" % (len(names), len(exp & set(names)), len(skipped),
                                                                  " ".join(skipped[:20])))
    if missing:
        sys.stderr.write("export names without prototype: %s\n" % " ".join(missing))

main()
