// FX Tree effects for the viewport (see docs/PLAN_FXTREE.md): the graph, its schedule and the evaluator.
// No Vulkan and no Softimage in here. A Backend (Vulkan in the viewport, plain C++ arrays in fx_test) makes the images and
// runs the operations; everything else (order, fusing of per-pixel nodes, bypass, reference counting, the image pool) is
// decided here, the way Blender's compositor does (compositor/intern/node_tree_evaluator.cc).
#pragma once
#include <map>
#include <string>
#include <vector>

namespace fx {

// A node is one FX Tree operator (its Softimage type name, e.g. "GaussianBlur") or the picture of the viewport ("Viewport").
struct Node {
    std::string type;
    std::string file;                 // ImageInput: the picture file of the clip
    bool active = true;               // an inactive node passes its first input through
    std::vector<int> inputs;          // by port: the upstream node's index, -1 not connected
    std::map<std::string, float> params;
    std::map<std::string, std::vector<float>> curves;   // FCurve parameters, 64 samples of input 0..1 (an unchanged default curve is left out)
    float Get(const char* name, float fallback) const { auto i = params.find(name); return i == params.end() ? fallback : i->second; }
};

struct Graph {
    std::vector<Node> nodes;
    int output = -1;                  // the node whose picture is the result
    int Add(const std::string& type, std::vector<int> inputs = {}, std::map<std::string, float> params = {});
};

enum class Kind {
    Source,           // a picture that comes from outside (the viewport): no operation
    Pixel,            // each output pixel depends on the same pixel of the inputs: neighbouring nodes of this kind are fused
    Neighbourhood,    // looks at other pixels: an operation of its own
};

// What the evaluator knows of an operator type. `inputs` is how many input ports count (an "Obey Matte" port after them is
// not applied yet and is reported). eval: one pixel, RGBA premultiplied, linear; in[port] -> out.
struct OpDef {
    const char* type;
    Kind kind;
    int inputs;
    void (*eval)(const float* const* in, const Node& node, float* out);
    bool (*supported)(const Node& node);     // null: always; false: this node's settings are not shown (it passes its first input through)
};
const OpDef* FindOp(const std::string& type);

// A step of the plan: a run of fused Pixel nodes, or one other node.
struct Operation {
    std::vector<int> nodes;                      // in evaluation order
    std::vector<std::vector<int>> nodeInputs;    // per node, the resolved upstream node per used port (-1: black)
    std::vector<int> inputs;                     // pictures that come from outside the run (node indices; -1: black), each once
    std::vector<int> outputs;                    // nodes of the run whose pictures are used outside it
    bool fused() const { return nodes.size() > 1; }
};

struct Plan {
    std::vector<Operation> operations;
    int result = -1;                             // node whose picture is the output (after bypass), -1: black
    std::vector<std::string> skipped;            // operators the viewport does not show (their input passes through)
    std::vector<std::string> notes;              // smaller things (an unused matte)
    std::string error;                           // set when the graph cannot run (a loop, a bad index)
};

// The program the viewport's GPU interpreter (shaders/fx_pixel.frag) runs for one node: a stream of vec4s, the first of which is
// (kind, destination register, input register A, input register B) and is left for the caller to fill, the rest the settings.
// Returns the number of vec4s written (the head included), 0 when there is no GPU form of this operator or it does not fit.
int GpuProgramStep(const Node& node, float* out, int capacity);

// How the viewport runs a neighbourhood operator: one or two passes of the line filter in shaders/fx_filter.frag (sizes in pixels of the
// viewport picture; the tree's own size is not known to it). A sharpen amount other than 0 makes the last pass add back the original.
struct FilterPass { int kind = 0; float dx = 1, dy = 0, radius = 0, sigma = 1, stride = 1; };   // kind 0 gaussian, 1 box, 2 quartic
struct FilterPlan { FilterPass pass[2]; int passes = 0; float sharpen = 0; bool high = false; float highBias = 0; };   // high: the last pass gives original * highBias + (original - blurred) * sharpen
bool GpuFilter(const Node& node, FilterPlan& plan);     // false: no GPU form of this operator

// The DepthOfField operator on the viewport's own depth (its Z Depth input is not used): the range in focus, how large the blur gets
// (pixels at the picture height of 1080, scaled with the real height) and its limit in pixels (0: none).
struct DofParams { float nearFocus = 10, farFocus = 20, strength = 24, maxRadius = 0; };
bool GpuDepthOfField(const Node& node, DofParams& dof);

// Transform3D (2D move, scale and turn about z), Crop (the outside shows the fill colour) and RadialBlur in shaders/fx_geometry.frag. The
// picture keeps the viewport's size; positions in the tree's pixels are taken against a 1920 x 1080 picture (the FX Tree's default size).
struct GeoParams { int kind = 0; float v[3][4] = {}; float fill[3] = {}; };   // v: the shader's p2, p3 and p4.rgb
bool GpuGeometry(const Node& node, GeoParams& geo);

// True when the picture of `node` is a matte made by an extract or Cutout operator somewhere up its first input chain: then the matte is its alpha, not its brightness.
bool MatteIsAlpha(const Graph& g, int node);

struct PlanLimits { int maxRunInputs = 8; int maxRunNodes = 64; };
Plan Compile(const Graph& graph, const PlanLimits& limits = PlanLimits());

// Runs a Pixel operation on one pixel: in[i] is the RGBA of op.inputs[i]; out[i] gets the RGBA of op.outputs[i].
// (The reference the generated shaders are checked against.)
void EvalPixel(const Graph& graph, const Operation& op, const float* const* in, float* const* out);

// One read of an FX Tree as text: lines "N<TAB>index<TAB>type<TAB>name<TAB>in0,in1,...<TAB>param=value;param=value;". An input operator
// (ClipInOp, FileInputOp) with "viewport" in its name becomes the "Viewport" source. output: the operator to show, or "" for the last
// one nothing else uses (an output operator, ClipOutOp, comes first when there is one).
bool ParseTreeText(const std::string& text, const std::string& output, Graph& graph, std::string& error, const std::string& preferred = "");
// preferred: the operator the user last clicked: it is the output when no output is named and it is connected to the viewport (or is it).

// ---- running a plan ---------------------------------------------------------------------------------------------------------

class Backend {
public:
    virtual ~Backend() {}
    virtual int Create(int width, int height) = 0;                  // a new image; its handle is >= 0
    virtual void Destroy(int image) = 0;
    virtual void Clear(int image, const float rgba[4]) = 0;
    // inputs parallel to op.inputs, outputs parallel to op.outputs (all of the one size)
    virtual void Run(const Graph& graph, const Operation& op, const std::vector<int>& inputs, const std::vector<int>& outputs) = 0;
};

struct Stats {
    int created = 0;       // images the backend was asked for
    int reused = 0;        // images taken from the pool instead
    int peakLive = 0;      // most images held at once (inputs and outputs of an operation together)
    int operations = 0;
};

struct Result {
    int image = -1;        // -1: nothing (an error)
    bool owned = false;    // false: it is a source picture, not to be released
};

class Evaluator {
public:
    explicit Evaluator(Backend& backend) : backend_(backend) {}
    ~Evaluator();
    // sources: node index -> image (made by the caller, still the caller's afterwards).
    Result Run(const Graph& graph, const Plan& plan, const std::map<int, int>& sources, int width, int height);
    void Release(const Result& result);          // returns an owned result to the pool
    void Trim();                                 // destroys the pooled images
    const Stats& stats() const { return stats_; }
    int pooled() const;

private:
    int Acquire(int width, int height);
    void Give(int image);
    Backend& backend_;
    std::map<std::pair<int, int>, std::vector<int>> free_;
    std::map<int, std::pair<int, int>> size_;    // every image made here
    int live_ = 0;
    Stats stats_;
};

}  // namespace fx
