// Hand-written "what an AOT pass would emit" for three PgScript loops, to measure the ceiling of
// compiling hot loops to C++ before writing the pass.
//
// Three versions of each loop:
//   untyped : every local is a boxed Value, every operation is the VM's own kernel (FAdd::apply,
//             the vector read of op_get_index, releases of temporaries...): a bytecode-to-C++
//             splice with the dispatch and decode gone, nothing else
//   typed   : what type inference allows: ints and floats unboxed in C++ locals, list elements
//             read with a type guard, PgScript semantics kept (47-bit int overflow checks,
//             almost-zero float division, negative indexing, none past the end). A failed guard
//             calls a cold bail() (here it throws; a real pass would resume in the untyped code)
//   plain   : idiomatic C++ on std::vector<double>, copies in and out included: the ceiling
//
// Registered as natives by registerAotNatives (aot_application.cpp), called from the bench scripts.

#include "Compiler/vm.h"
#include "Compiler/decoded_fusion.h"
#include "pgconstant.h"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <vector>

using namespace pg;
using namespace pg::fusion;

namespace
{
    const auto startTime = std::chrono::steady_clock::now();

    [[gnu::cold, gnu::noinline, noreturn]] void bail(const char* why)
    {
        throw std::runtime_error(std::string("aot guard failed: ") + why);
    }

    // ======================================================================================
    // Untyped helpers: one per spliced handler
    // ======================================================================================

    PG_FUSION_INLINE void rel(VM* vm, Value v) { vm->releaseAndDelete(v); }

    // A binary op on two borrowed operands (locals, constants)
    template <class F>
    PG_FUSION_INLINE Value op(VM* vm, Value a, Value b) { return F::apply(vm, a, b); }

    // A binary op on stack temporaries: they are released after, as the stack handler does
    template <class F>
    PG_FUSION_INLINE Value opT(VM* vm, Value a, Value b)
    {
        const Value r = F::apply(vm, a, b);
        rel(vm, a);
        rel(vm, b);
        return r;
    }

    template <class F>
    PG_FUSION_INLINE bool cond(VM* vm, Value a, Value b) { return F::applyCond(vm, a, b); }

    // A local overwritten: the old value released
    PG_FUSION_INLINE void assign(VM* vm, Value& local, Value v)
    {
        rel(vm, local);
        local = v;
    }

    [[gnu::noinline]] Value getIndexSlow(VM* vm, Value target, Value index)
    {
        if (IS_INSTANCE(target) and IS_INT(index))
        {
            ObjInstance* inst = vm->asInstance(target);

            if (const Value* found = inst->findInt(AS_INT(index)))
                return vm->retainValue(*found);

            // No __get on the bench's tables: a missing key reads none
            return makeNoneValue();
        }

        bail("index not modelled");
    }

    // op_get_index_decoded's vector path: target borrowed, index consumed, the element owned
    PG_FUSION_INLINE Value getIndexU(VM* vm, Value target, Value index)
    {
        if (IS_VECTOR(target) and IS_INT(index))
        {
            ObjVector* vec = vm->asVector(target);
            int64_t idx = AS_INT(index);
            const int64_t size = static_cast<int64_t>(vec->fields.size());

            if (idx < 0)
                idx += size;

            if (static_cast<uint64_t>(idx) >= static_cast<uint64_t>(size))
                return makeNoneValue();

            return vm->retainValue(vec->fields[idx]);
        }

        Value r = getIndexSlow(vm, target, index);
        rel(vm, index);
        return r;
    }

    // op_set_index's vector path: target borrowed, index consumed, value's reference taken
    PG_FUSION_INLINE void setIndexU(VM* vm, Value target, Value index, Value value)
    {
        if (IS_VECTOR(target) and IS_INT(index))
        {
            ObjVector* vec = vm->asVector(target);
            int64_t idx = AS_INT(index);
            const int64_t size = static_cast<int64_t>(vec->fields.size());

            if (idx < 0)
                idx += size;

            if (static_cast<uint64_t>(idx) < static_cast<uint64_t>(size))
            {
                rel(vm, vec->fields[idx]);
                vec->fields[idx] = value;
                return;
            }
        }

        bail("set index not modelled");
    }

    // A native called through its value (a global the untyped code cannot assume)
    PG_FUSION_INLINE Value callNative(VM* vm, Value fn, Value arg)
    {
        if (not IS_NAT_FUNC(fn))
            bail("not a native");

        Value args[1] = { arg };
        return vm->asNativeFunc(fn)->function(vm, 1, args);
    }

    // ======================================================================================
    // Typed helpers
    // ======================================================================================

    // A list element as op_get_index reads it, the list known to be a vector
    PG_FUSION_INLINE Value elem(const ObjVector* vec, int64_t idx)
    {
        const int64_t size = static_cast<int64_t>(vec->fields.size());

        if (idx < 0)
            idx += size;

        if (static_cast<uint64_t>(idx) >= static_cast<uint64_t>(size))
            return makeNoneValue();

        return vec->fields[idx];
    }

    PG_FUSION_INLINE double elemF(const ObjVector* vec, int64_t idx)
    {
        const Value e = elem(vec, idx);

        if (not IS_DOUBLE(e))
            bail("element not a float");

        return AS_DOUBLE(e);
    }

    PG_FUSION_INLINE int64_t elemI(const ObjVector* vec, int64_t idx)
    {
        const Value e = elem(vec, idx);

        if (not IS_INT(e))
            bail("element not an int");

        return AS_INT(e);
    }

    PG_FUSION_INLINE void setElemF(VM* vm, ObjVector* vec, int64_t idx, double d)
    {
        const int64_t size = static_cast<int64_t>(vec->fields.size());

        if (idx < 0)
            idx += size;

        if (static_cast<uint64_t>(idx) >= static_cast<uint64_t>(size))
            bail("set index out of the list");

        rel(vm, vec->fields[idx]);
        vec->fields[idx] = FLOAT_VAL(d);
    }

    // float / float as divideValues does it: an almost-zero divisor goes to the slow path
    PG_FUSION_INLINE double divF(double a, double b)
    {
        if (not areNotAlmostEqual(static_cast<float>(b), 0.0f))
            bail("float division by almost zero");

        return a / b;
    }

    PG_FUSION_INLINE int64_t addI(int64_t a, int64_t b) { return checkedInt(a + b); }
    PG_FUSION_INLINE int64_t subI(int64_t a, int64_t b) { return checkedInt(a - b); }
    PG_FUSION_INLINE int64_t mulI(int64_t a, int64_t b) { return checkedMultiply(a, b); }

    // ======================================================================================
    // compute_pi
    // ======================================================================================

    Value piUntyped(VM* vm, Value iterations)
    {
        Value pi = INT_VAL(0);
        Value i = INT_VAL(0);

        while (cond<FLess>(vm, i, iterations))
        {
            Value term = op<FDivide>(vm, FLOAT_VAL(1.0), opT<FAdd>(vm, op<FMultiply>(vm, INT_VAL(2), i), INT_VAL(1)));
            Value even = opT<FSubtract>(vm, i, opT<FMultiply>(vm, op<FDivide>(vm, i, INT_VAL(2)), INT_VAL(2)));

            if (cond<FEqual>(vm, even, INT_VAL(0)))
                assign(vm, pi, op<FAdd>(vm, pi, term));

            if (cond<FEqual>(vm, even, INT_VAL(1)))
                assign(vm, pi, op<FSubtract>(vm, pi, term));

            assign(vm, i, op<FAdd>(vm, i, INT_VAL(1)));

            rel(vm, term);
            rel(vm, even);
        }

        const Value r = op<FMultiply>(vm, INT_VAL(4), pi);
        rel(vm, pi);
        rel(vm, i);
        return r;
    }

    Value piTyped(VM* vm, Value iterations)
    {
        if (not IS_INT(iterations))
            return piUntyped(vm, iterations);

        const int64_t n = AS_INT(iterations);

        // pi is an int until its first addition of a float: a two-state local
        bool piIsFloat = false;
        int64_t piI = 0;
        double piF = 0.0;

        for (int64_t i = 0; i < n; i = addI(i, 1))
        {
            const int64_t t = addI(mulI(2, i), 1);

            if (t == 0)
                bail("division by zero");

            const double term = 1.0 / static_cast<double>(t);
            const int64_t even = subI(i, mulI(i / 2, 2));

            if (even == 0)
            {
                piF = (piIsFloat ? piF : static_cast<double>(piI)) + term;
                piIsFloat = true;
            }

            if (even == 1)
            {
                piF = (piIsFloat ? piF : static_cast<double>(piI)) - term;
                piIsFloat = true;
            }
        }

        return piIsFloat ? FLOAT_VAL(4.0 * piF) : INT_VAL(mulI(4, piI));
    }

    Value piPlain(VM*, Value iterations)
    {
        const int64_t n = AS_INT(iterations);
        double pi = 0.0;

        for (int64_t i = 0; i < n; ++i)
        {
            const double term = 1.0 / static_cast<double>(2 * i + 1);

            if ((i & 1) == 0)
                pi += term;
            else
                pi -= term;
        }

        return FLOAT_VAL(4.0 * pi);
    }

    // ======================================================================================
    // matmul
    // ======================================================================================

    void matmulUntyped(VM* vm, Value A, Value B, Value C, Value n)
    {
        Value i = INT_VAL(0);

        while (cond<FLess>(vm, i, n))
        {
            Value j = INT_VAL(0);

            while (cond<FLess>(vm, j, n))
            {
                Value s = FLOAT_VAL(0.0);
                Value k = INT_VAL(0);

                while (cond<FLess>(vm, k, n))
                {
                    const Value a = getIndexU(vm, A, opT<FAdd>(vm, op<FMultiply>(vm, i, n), k));
                    const Value b = getIndexU(vm, B, opT<FAdd>(vm, op<FMultiply>(vm, k, n), j));

                    assign(vm, s, op<FAdd>(vm, s, opT<FMultiply>(vm, a, b)));
                    assign(vm, k, op<FAdd>(vm, k, INT_VAL(1)));
                }

                setIndexU(vm, C, opT<FAdd>(vm, op<FMultiply>(vm, i, n), j), vm->retainValue(s));

                rel(vm, k);
                rel(vm, s);
                assign(vm, j, op<FAdd>(vm, j, INT_VAL(1)));
            }

            rel(vm, j);
            assign(vm, i, op<FAdd>(vm, i, INT_VAL(1)));
        }

        rel(vm, i);
    }

    void matmulTyped(VM* vm, Value A, Value B, Value C, Value nV)
    {
        if (not (IS_VECTOR(A) and IS_VECTOR(B) and IS_VECTOR(C) and IS_INT(nV)))
            return matmulUntyped(vm, A, B, C, nV);

        const ObjVector* a = vm->asVector(A);
        const ObjVector* b = vm->asVector(B);
        ObjVector* c = vm->asVector(C);
        const int64_t n = AS_INT(nV);

        for (int64_t i = 0; i < n; i = addI(i, 1))
        {
            for (int64_t j = 0; j < n; j = addI(j, 1))
            {
                // s starts a float and only float * float is added (the elements' guards)
                double s = 0.0;

                for (int64_t k = 0; k < n; k = addI(k, 1))
                    s = s + elemF(a, addI(mulI(i, n), k)) * elemF(b, addI(mulI(k, n), j));

                setElemF(vm, c, addI(mulI(i, n), j), s);
            }
        }
    }

    // Typed plus one range fact: with 0 <= i, j, k < n < 2^23, i * n + k cannot pass 47 bits, so the
    // index arithmetic needs no overflow check (an entry guard on n proves it for the whole loop)
    void matmulTypedRange(VM* vm, Value A, Value B, Value C, Value nV)
    {
        if (not (IS_VECTOR(A) and IS_VECTOR(B) and IS_VECTOR(C) and IS_INT(nV)) or AS_INT(nV) >= (int64_t(1) << 23))
            return matmulTyped(vm, A, B, C, nV);

        const ObjVector* a = vm->asVector(A);
        const ObjVector* b = vm->asVector(B);
        ObjVector* c = vm->asVector(C);
        const int64_t n = AS_INT(nV);

        for (int64_t i = 0; i < n; ++i)
            for (int64_t j = 0; j < n; ++j)
            {
                double s = 0.0;

                for (int64_t k = 0; k < n; ++k)
                    s = s + elemF(a, i * n + k) * elemF(b, k * n + j);

                setElemF(vm, c, i * n + j, s);
            }
    }

    void matmulPlain(VM* vm, Value A, Value B, Value C, Value nV)
    {
        const size_t n = static_cast<size_t>(AS_INT(nV));
        std::vector<double> a(n * n), b(n * n), c(n * n);

        for (size_t p = 0; p < n * n; ++p)
        {
            a[p] = AS_DOUBLE(vm->asVector(A)->fields[p]);
            b[p] = AS_DOUBLE(vm->asVector(B)->fields[p]);
        }

        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j)
            {
                double s = 0.0;

                for (size_t k = 0; k < n; ++k)
                    s += a[i * n + k] * b[k * n + j];

                c[i * n + j] = s;
            }

        ObjVector* out = vm->asVector(C);

        for (size_t p = 0; p < n * n; ++p)
        {
            rel(vm, out->fields[p]);
            out->fields[p] = FLOAT_VAL(c[p]);
        }
    }

    // ======================================================================================
    // boids: flockStep of bench_boids.pg (the neighbour loop of the boids sample's flock.pg)
    // ======================================================================================

    constexpr double RADIUS = 40.0;
    constexpr double SEPARATION_RADIUS = 16.0;
    constexpr double SEPARATION = 2400.0;
    constexpr double ALIGNMENT = 1.0;
    // PgScript reads a float literal with std::stof (cparser.cpp floatNumber): 0.8 is 0.8f widened
    constexpr double COHESION = static_cast<double>(0.8f);
    constexpr double EPSILON = static_cast<double>(0.0001f);
    constexpr double MIN_SPEED = 60.0;
    constexpr double MAX_SPEED = 160.0;

    enum BoidArg { XS, YS, VXS, VYS, CXS, CYS, GRID, N, DT, WIDTH, HEIGHT, OUTX, OUTY, OUTVX, OUTVY, SQRT, TOFLOAT, BOID_ARGS };

    // cellKey(cx, cy): a constant top-level function, compiled with the loop and called directly
    PG_FUSION_INLINE Value cellKeyU(VM* vm, Value cx, Value cy)
    {
        return opT<FAdd>(vm, op<FMultiply>(vm, cx, INT_VAL(10000)), cy);
    }

    void boidsUntyped(VM* vm, Value* args)
    {
        const Value xs = args[XS], ys = args[YS], vxs = args[VXS], vys = args[VYS];
        const Value cxs = args[CXS], cys = args[CYS], grid = args[GRID], n = args[N], dt = args[DT];
        const Value width = args[WIDTH], height = args[HEIGHT];
        const Value outX = args[OUTX], outY = args[OUTY], outVx = args[OUTVX], outVy = args[OUTVY];
        const Value sqrtFn = args[SQRT], toFloatFn = args[TOFLOAT];

        const Value radius2 = op<FMultiply>(vm, FLOAT_VAL(RADIUS), FLOAT_VAL(RADIUS));
        const Value separation2 = op<FMultiply>(vm, FLOAT_VAL(SEPARATION_RADIUS), FLOAT_VAL(SEPARATION_RADIUS));

        Value i = INT_VAL(0);

        while (cond<FLess>(vm, i, n))
        {
            Value x = getIndexU(vm, xs, i);
            Value y = getIndexU(vm, ys, i);
            Value vx = getIndexU(vm, vxs, i);
            Value vy = getIndexU(vm, vys, i);
            Value cx = getIndexU(vm, cxs, i);
            Value cy = getIndexU(vm, cys, i);

            Value count = INT_VAL(0);
            Value meanVx = FLOAT_VAL(0.0), meanVy = FLOAT_VAL(0.0);
            Value centreX = FLOAT_VAL(0.0), centreY = FLOAT_VAL(0.0);
            Value awayX = FLOAT_VAL(0.0), awayY = FLOAT_VAL(0.0);

            Value dx = INT_VAL(-1);

            while (cond<FLessEqual>(vm, dx, INT_VAL(1)))
            {
                Value column = cellKeyU(vm, op<FAdd>(vm, cx, dx), cy);
                Value dy = INT_VAL(-1);

                while (cond<FLessEqual>(vm, dy, INT_VAL(1)))
                {
                    Value cell = getIndexU(vm, grid, op<FAdd>(vm, column, dy));

                    if (cond<FNotEqual>(vm, cell, NoneValue))
                    {
                        if (not IS_VECTOR(cell))
                            bail("for-in over a non-list");

                        for (size_t p = 0; p < vm->asVector(cell)->fields.size(); ++p)
                        {
                            Value j = vm->retainValue(vm->asVector(cell)->fields[p]);

                            Value ox = opT<FSubtract>(vm, getIndexU(vm, xs, j), x);
                            Value oy = opT<FSubtract>(vm, getIndexU(vm, ys, j), y);
                            Value d2 = opT<FAdd>(vm, op<FMultiply>(vm, ox, ox), op<FMultiply>(vm, oy, oy));

                            if (cond<FLess>(vm, d2, radius2))
                            {
                                assign(vm, count, op<FAdd>(vm, count, INT_VAL(1)));
                                assign(vm, meanVx, opT<FAdd>(vm, meanVx, getIndexU(vm, vxs, j)));
                                assign(vm, meanVy, opT<FAdd>(vm, meanVy, getIndexU(vm, vys, j)));
                                assign(vm, centreX, opT<FAdd>(vm, centreX, getIndexU(vm, xs, j)));
                                assign(vm, centreY, opT<FAdd>(vm, centreY, getIndexU(vm, ys, j)));

                                if (cond<FLess>(vm, d2, separation2) and cond<FGreater>(vm, d2, FLOAT_VAL(EPSILON)))
                                {
                                    assign(vm, awayX, opT<FSubtract>(vm, awayX, op<FDivide>(vm, ox, d2)));
                                    assign(vm, awayY, opT<FSubtract>(vm, awayY, op<FDivide>(vm, oy, d2)));
                                }
                            }

                            rel(vm, ox);
                            rel(vm, oy);
                            rel(vm, d2);
                            rel(vm, j);
                        }
                    }

                    rel(vm, cell);
                    assign(vm, dy, op<FAdd>(vm, dy, INT_VAL(1)));
                }

                rel(vm, dy);
                rel(vm, column);
                assign(vm, dx, op<FAdd>(vm, dx, INT_VAL(1)));
            }

            rel(vm, dx);

            assign(vm, count, op<FSubtract>(vm, count, INT_VAL(1)));
            assign(vm, meanVx, op<FSubtract>(vm, meanVx, vx));
            assign(vm, meanVy, op<FSubtract>(vm, meanVy, vy));
            assign(vm, centreX, op<FSubtract>(vm, centreX, x));
            assign(vm, centreY, op<FSubtract>(vm, centreY, y));

            if (cond<FGreater>(vm, count, INT_VAL(0)))
            {
                Value c = callNative(vm, toFloatFn, count);

                Value ax = opT<FAdd>(vm,
                    opT<FAdd>(vm,
                        opT<FMultiply>(vm, FLOAT_VAL(ALIGNMENT), opT<FSubtract>(vm, op<FDivide>(vm, meanVx, c), vx)),
                        opT<FMultiply>(vm, FLOAT_VAL(COHESION), opT<FSubtract>(vm, op<FDivide>(vm, centreX, c), x))),
                    op<FMultiply>(vm, FLOAT_VAL(SEPARATION), awayX));
                Value ay = opT<FAdd>(vm,
                    opT<FAdd>(vm,
                        opT<FMultiply>(vm, FLOAT_VAL(ALIGNMENT), opT<FSubtract>(vm, op<FDivide>(vm, meanVy, c), vy)),
                        opT<FMultiply>(vm, FLOAT_VAL(COHESION), opT<FSubtract>(vm, op<FDivide>(vm, centreY, c), y))),
                    op<FMultiply>(vm, FLOAT_VAL(SEPARATION), awayY));

                assign(vm, vx, opT<FAdd>(vm, vx, op<FMultiply>(vm, ax, dt)));
                assign(vm, vy, opT<FAdd>(vm, vy, op<FMultiply>(vm, ay, dt)));

                rel(vm, ax);
                rel(vm, ay);
                rel(vm, c);
            }

            Value speed = callNative(vm, sqrtFn, opT<FAdd>(vm, op<FMultiply>(vm, vx, vx), op<FMultiply>(vm, vy, vy)));

            if (cond<FGreater>(vm, speed, FLOAT_VAL(MAX_SPEED)))
            {
                assign(vm, vx, opT<FDivide>(vm, op<FMultiply>(vm, vx, FLOAT_VAL(MAX_SPEED)), speed));
                assign(vm, vy, opT<FDivide>(vm, op<FMultiply>(vm, vy, FLOAT_VAL(MAX_SPEED)), speed));
            }
            else if (cond<FLess>(vm, speed, FLOAT_VAL(MIN_SPEED)) and cond<FGreater>(vm, speed, FLOAT_VAL(EPSILON)))
            {
                assign(vm, vx, opT<FDivide>(vm, op<FMultiply>(vm, vx, FLOAT_VAL(MIN_SPEED)), speed));
                assign(vm, vy, opT<FDivide>(vm, op<FMultiply>(vm, vy, FLOAT_VAL(MIN_SPEED)), speed));
            }

            assign(vm, x, opT<FAdd>(vm, x, op<FMultiply>(vm, vx, dt)));
            assign(vm, y, opT<FAdd>(vm, y, op<FMultiply>(vm, vy, dt)));

            if (cond<FLess>(vm, x, FLOAT_VAL(0.0))) assign(vm, x, op<FAdd>(vm, x, width));
            if (cond<FGreaterEqual>(vm, x, width)) assign(vm, x, op<FSubtract>(vm, x, width));
            if (cond<FLess>(vm, y, FLOAT_VAL(0.0))) assign(vm, y, op<FAdd>(vm, y, height));
            if (cond<FGreaterEqual>(vm, y, height)) assign(vm, y, op<FSubtract>(vm, y, height));

            setIndexU(vm, outX, i, vm->retainValue(x));
            setIndexU(vm, outY, i, vm->retainValue(y));
            setIndexU(vm, outVx, i, vm->retainValue(vx));
            setIndexU(vm, outVy, i, vm->retainValue(vy));

            for (Value v : { x, y, vx, vy, cx, cy, count, meanVx, meanVy, centreX, centreY, awayX, awayY, speed })
                rel(vm, v);

            assign(vm, i, op<FAdd>(vm, i, INT_VAL(1)));
        }

        rel(vm, i);
    }

    void boidsTyped(VM* vm, Value* args)
    {
        // Entry guards: the parameters' types, the grid a plain table (no __get), the natives the
        // ones the compiler knows. Any miss runs the untyped code
        for (int a : { XS, YS, VXS, VYS, CXS, CYS, OUTX, OUTY, OUTVX, OUTVY })
            if (not IS_VECTOR(args[a]))
                return boidsUntyped(vm, args);

        if (not (IS_INSTANCE(args[GRID]) and IS_INT(args[N]) and IS_DOUBLE(args[DT]) and IS_DOUBLE(args[WIDTH]) and IS_DOUBLE(args[HEIGHT])))
            return boidsUntyped(vm, args);

        ObjInstance* grid = vm->asInstance(args[GRID]);

        if (grid->klass and grid->klass->hasGetMeta())
            return boidsUntyped(vm, args);

        const ObjVector* xs = vm->asVector(args[XS]);
        const ObjVector* ys = vm->asVector(args[YS]);
        const ObjVector* vxs = vm->asVector(args[VXS]);
        const ObjVector* vys = vm->asVector(args[VYS]);
        const ObjVector* cxs = vm->asVector(args[CXS]);
        const ObjVector* cys = vm->asVector(args[CYS]);
        ObjVector* outX = vm->asVector(args[OUTX]);
        ObjVector* outY = vm->asVector(args[OUTY]);
        ObjVector* outVx = vm->asVector(args[OUTVX]);
        ObjVector* outVy = vm->asVector(args[OUTVY]);

        const int64_t n = AS_INT(args[N]);
        const double dt = AS_DOUBLE(args[DT]);
        const double width = AS_DOUBLE(args[WIDTH]);
        const double height = AS_DOUBLE(args[HEIGHT]);

        const double radius2 = RADIUS * RADIUS;
        const double separation2 = SEPARATION_RADIUS * SEPARATION_RADIUS;

        for (int64_t i = 0; i < n; i = addI(i, 1))
        {
            double x = elemF(xs, i);
            double y = elemF(ys, i);
            double vx = elemF(vxs, i);
            double vy = elemF(vys, i);
            const int64_t cx = elemI(cxs, i);
            const int64_t cy = elemI(cys, i);

            int64_t count = 0;
            double meanVx = 0.0, meanVy = 0.0, centreX = 0.0, centreY = 0.0, awayX = 0.0, awayY = 0.0;

            for (int64_t dx = -1; dx <= 1; dx = addI(dx, 1))
            {
                const int64_t column = addI(mulI(addI(cx, dx), 10000), cy);

                for (int64_t dy = -1; dy <= 1; dy = addI(dy, 1))
                {
                    // Borrowed: nothing in the loop writes the grid, so the cell outlives it
                    const Value* found = grid->findInt(addI(column, dy));

                    if (found == nullptr or IS_NONE(*found))
                        continue;

                    if (not IS_VECTOR(*found))
                        bail("for-in over a non-list");

                    const ObjVector* cell = vm->asVector(*found);

                    for (size_t p = 0; p < cell->fields.size(); ++p)
                    {
                        if (not IS_INT(cell->fields[p]))
                            bail("cell entry not an int");

                        const int64_t j = AS_INT(cell->fields[p]);

                        const double ox = elemF(xs, j) - x;
                        const double oy = elemF(ys, j) - y;
                        const double d2 = ox * ox + oy * oy;

                        if (d2 < radius2)
                        {
                            count = addI(count, 1);
                            meanVx = meanVx + elemF(vxs, j);
                            meanVy = meanVy + elemF(vys, j);
                            centreX = centreX + elemF(xs, j);
                            centreY = centreY + elemF(ys, j);

                            if (d2 < separation2 and d2 > EPSILON)
                            {
                                awayX = awayX - divF(ox, d2);
                                awayY = awayY - divF(oy, d2);
                            }
                        }
                    }
                }
            }

            count = subI(count, 1);
            meanVx = meanVx - vx;
            meanVy = meanVy - vy;
            centreX = centreX - x;
            centreY = centreY - y;

            if (count > 0)
            {
                const double c = static_cast<double>(count);

                const double ax = ALIGNMENT * (divF(meanVx, c) - vx) + COHESION * (divF(centreX, c) - x) + SEPARATION * awayX;
                const double ay = ALIGNMENT * (divF(meanVy, c) - vy) + COHESION * (divF(centreY, c) - y) + SEPARATION * awayY;

                vx = vx + ax * dt;
                vy = vy + ay * dt;
            }

            const double speed = std::sqrt(vx * vx + vy * vy);

            if (speed > MAX_SPEED)
            {
                vx = divF(vx * MAX_SPEED, speed);
                vy = divF(vy * MAX_SPEED, speed);
            }
            else if (speed < MIN_SPEED and speed > EPSILON)
            {
                vx = divF(vx * MIN_SPEED, speed);
                vy = divF(vy * MIN_SPEED, speed);
            }

            x = x + vx * dt;
            y = y + vy * dt;

            if (x < 0.0) x = x + width;
            if (x >= width) x = x - width;
            if (y < 0.0) y = y + height;
            if (y >= height) y = y - height;

            setElemF(vm, outX, i, x);
            setElemF(vm, outY, i, y);
            setElemF(vm, outVx, i, vx);
            setElemF(vm, outVy, i, vy);
        }
    }

    void boidsPlain(VM* vm, Value* args)
    {
        const size_t n = static_cast<size_t>(AS_INT(args[N]));
        const double dt = AS_DOUBLE(args[DT]);
        const double width = AS_DOUBLE(args[WIDTH]);
        const double height = AS_DOUBLE(args[HEIGHT]);

        auto floats = [&](int a) {
            std::vector<double> out(n);
            for (size_t p = 0; p < n; ++p) out[p] = AS_DOUBLE(vm->asVector(args[a])->fields[p]);
            return out;
        };
        auto ints = [&](int a) {
            std::vector<int64_t> out(n);
            for (size_t p = 0; p < n; ++p) out[p] = AS_INT(vm->asVector(args[a])->fields[p]);
            return out;
        };

        const std::vector<double> xs = floats(XS), ys = floats(YS), vxs = floats(VXS), vys = floats(VYS);
        const std::vector<int64_t> cxs = ints(CXS), cys = ints(CYS);

        std::unordered_map<int64_t, std::vector<int>> grid;
        vm->asInstance(args[GRID])->forEachInt([&](int64_t key, Value& cell) {
            auto& out = grid[key];
            for (Value v : vm->asVector(cell)->fields) out.push_back(static_cast<int>(AS_INT(v)));
        });

        std::vector<double> ox_(n), oy_(n), ovx(n), ovy(n);

        for (size_t i = 0; i < n; ++i)
        {
            double x = xs[i], y = ys[i], vx = vxs[i], vy = vys[i];
            int64_t count = 0;
            double meanVx = 0, meanVy = 0, centreX = 0, centreY = 0, awayX = 0, awayY = 0;

            for (int64_t dx = -1; dx <= 1; ++dx)
                for (int64_t dy = -1; dy <= 1; ++dy)
                {
                    auto it = grid.find((cxs[i] + dx) * 10000 + cys[i] + dy);
                    if (it == grid.end()) continue;

                    for (int j : it->second)
                    {
                        const double ox = xs[j] - x, oy = ys[j] - y, d2 = ox * ox + oy * oy;

                        if (d2 < RADIUS * RADIUS)
                        {
                            ++count;
                            meanVx += vxs[j]; meanVy += vys[j]; centreX += xs[j]; centreY += ys[j];

                            if (d2 < SEPARATION_RADIUS * SEPARATION_RADIUS and d2 > EPSILON)
                            {
                                awayX -= ox / d2;
                                awayY -= oy / d2;
                            }
                        }
                    }
                }

            --count;
            meanVx -= vx; meanVy -= vy; centreX -= x; centreY -= y;

            if (count > 0)
            {
                const double c = static_cast<double>(count);
                const double ax = ALIGNMENT * (meanVx / c - vx) + COHESION * (centreX / c - x) + SEPARATION * awayX;
                const double ay = ALIGNMENT * (meanVy / c - vy) + COHESION * (centreY / c - y) + SEPARATION * awayY;
                vx += ax * dt;
                vy += ay * dt;
            }

            const double speed = std::sqrt(vx * vx + vy * vy);

            if (speed > MAX_SPEED) { vx = vx * MAX_SPEED / speed; vy = vy * MAX_SPEED / speed; }
            else if (speed < MIN_SPEED and speed > EPSILON) { vx = vx * MIN_SPEED / speed; vy = vy * MIN_SPEED / speed; }

            x += vx * dt; y += vy * dt;
            if (x < 0.0) x += width;
            if (x >= width) x -= width;
            if (y < 0.0) y += height;
            if (y >= height) y -= height;

            ox_[i] = x; oy_[i] = y; ovx[i] = vx; ovy[i] = vy;
        }

        auto store = [&](int a, const std::vector<double>& from) {
            ObjVector* out = vm->asVector(args[a]);
            for (size_t p = 0; p < n; ++p) { rel(vm, out->fields[p]); out->fields[p] = FLOAT_VAL(from[p]); }
        };

        store(OUTX, ox_); store(OUTY, oy_); store(OUTVX, ovx); store(OUTVY, ovy);
    }

    void needArgs(int argCount, int expected, const char* name)
    {
        if (argCount != expected)
            throw std::runtime_error(std::string(name) + ": wrong argument count");
    }
}

void registerAotNatives(VM* vm)
{
    // Nanoseconds since the start, an int (fits the 47 bits for 19 hours)
    vm->defineNative("clockNs", [](VM*, int, Value*) -> Value {
        return makeIntValue(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - startTime).count());
    });

    // Two values with the same bits (floats compared exactly, not almost)
    vm->defineNative("sameBits", [](VM*, int argCount, Value* args) -> Value {
        needArgs(argCount, 2, "sameBits");
        return makeBoolValue(args[0] == args[1]);
    });

    // How many elements of two lists differ in their bits
    vm->defineNative("listDiffs", [](VM* vm, int argCount, Value* args) -> Value {
        needArgs(argCount, 2, "listDiffs");
        const auto& a = vm->asVector(args[0])->fields;
        const auto& b = vm->asVector(args[1])->fields;

        if (a.size() != b.size())
            return makeIntValue(-1);

        int64_t diffs = 0;
        for (size_t p = 0; p < a.size(); ++p)
            diffs += a[p] != b[p];

        return makeIntValue(diffs);
    });

    vm->defineNative("piUntyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 1, "piUntyped"); return piUntyped(vm, args[0]); });
    vm->defineNative("piTyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 1, "piTyped"); return piTyped(vm, args[0]); });
    vm->defineNative("piPlain", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 1, "piPlain"); return piPlain(vm, args[0]); });

    vm->defineNative("matmulUntyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 4, "matmulUntyped"); matmulUntyped(vm, args[0], args[1], args[2], args[3]); return makeNoneValue(); });
    vm->defineNative("matmulTyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 4, "matmulTyped"); matmulTyped(vm, args[0], args[1], args[2], args[3]); return makeNoneValue(); });
    vm->defineNative("matmulTypedRange", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 4, "matmulTypedRange"); matmulTypedRange(vm, args[0], args[1], args[2], args[3]); return makeNoneValue(); });
    vm->defineNative("matmulPlain", [](VM* vm, int argCount, Value* args) { needArgs(argCount, 4, "matmulPlain"); matmulPlain(vm, args[0], args[1], args[2], args[3]); return makeNoneValue(); });

    vm->defineNative("boidsUntyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, BOID_ARGS, "boidsUntyped"); boidsUntyped(vm, args); return makeNoneValue(); });
    vm->defineNative("boidsTyped", [](VM* vm, int argCount, Value* args) { needArgs(argCount, BOID_ARGS, "boidsTyped"); boidsTyped(vm, args); return makeNoneValue(); });
    vm->defineNative("boidsPlain", [](VM* vm, int argCount, Value* args) { needArgs(argCount, BOID_ARGS, "boidsPlain"); boidsPlain(vm, args); return makeNoneValue(); });
}
