// JsonSchema: checks a config file against its JSON Schema (SR-14, IF-06; UT-18).
#include "JsonSchema.h"

#include <cmath>
#include <optional>
#include <regex>
#include <utility>

namespace srxr::config::json {

namespace {

enum TypeBit : unsigned {
    kNull = 1u << 0,
    kBool = 1u << 1,
    kNumber = 1u << 2,
    kInteger = 1u << 3,
    kString = 1u << 4,
    kArray = 1u << 5,
    kObject = 1u << 6,
};

struct TypeName {
    const char* name;
    unsigned bit;
};
constexpr TypeName kTypeNames[] = {
    {"null", kNull},     {"boolean", kBool}, {"number", kNumber}, {"integer", kInteger},
    {"string", kString}, {"array", kArray},  {"object", kObject},
};

struct Node {
    bool alwaysFalse = false;  // the schema `false`
    unsigned types = 0;        // 0: any type
    std::vector<std::pair<std::string, int>> properties;
    std::vector<std::string> required;
    bool additionalFalse = false;
    int additional = -1;  // additionalProperties as a schema
    int items = -1;
    std::optional<std::size_t> minItems, maxItems, minLength, maxLength;
    std::optional<std::regex> pattern;
    std::string patternText;
    bool hasEnum = false;
    std::vector<Value> enumValues;
    bool hasConst = false;
    Value constValue;
    std::optional<double> minimum, maximum, exclusiveMinimum, exclusiveMaximum;
    std::vector<int> allOf;
    int ifNode = -1, thenNode = -1, elseNode = -1;
    int ref = -1;
    std::string refName;   // until resolved
    std::string location;  // where in the schema, for load errors
};

bool isInteger(const Value& v)
{
    return v.type == Type::Number && std::isfinite(v.number) && std::floor(v.number) == v.number;
}

bool sameValue(const Value& a, const Value& b)
{
    if (a.type != b.type) {
        return false;
    }
    switch (a.type) {
    case Type::Null: return true;
    case Type::Bool: return a.boolean == b.boolean;
    case Type::Number: return a.number == b.number;
    case Type::String: return a.text == b.text;
    case Type::Array:
        if (a.items.size() != b.items.size()) {
            return false;
        }
        for (std::size_t k = 0; k < a.items.size(); ++k) {
            if (!sameValue(a.items[k], b.items[k])) {
                return false;
            }
        }
        return true;
    case Type::Object:
        if (a.members.size() != b.members.size()) {
            return false;
        }
        for (const auto& member : a.members) {
            const Value* other = b.find(member.first);
            if (other == nullptr || !sameValue(member.second, *other)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

// A value as it would be written in the file, for messages: "box", 1, true.
std::string literal(const Value& v)
{
    switch (v.type) {
    case Type::Null: return "null";
    case Type::Bool: return v.boolean ? "true" : "false";
    case Type::Number: return formatNumber(v.number);
    case Type::String: return "\"" + v.text + "\"";
    case Type::Array: return "an array";
    case Type::Object: return "an object";
    }
    return "?";
}

std::string typeNames(unsigned types)
{
    std::string out;
    for (const TypeName& t : kTypeNames) {
        if ((types & t.bit) != 0) {
            if (!out.empty()) {
                out += " or ";
            }
            out += (t.bit == kInteger || t.bit == kArray || t.bit == kObject) ? std::string("an ") + t.name
                   : (t.bit == kNull)                                       ? std::string("null")
                                                                            : std::string("a ") + t.name;
        }
    }
    return out;
}

std::size_t codePoints(const std::string& text)
{
    std::size_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

class Compiler {
public:
    explicit Compiler(std::vector<Node>& nodes) : nodes_(nodes) {}

    std::vector<std::pair<std::string, int>> defs;
    std::string error;

    int compile(const Value& v, const std::string& where, bool root)
    {
        const int index = static_cast<int>(nodes_.size());
        nodes_.emplace_back();
        nodes_[static_cast<std::size_t>(index)].location = where;
        if (v.type == Type::Bool) {
            nodes_[static_cast<std::size_t>(index)].alwaysFalse = !v.boolean;
            return index;
        }
        if (v.type != Type::Object) {
            return fail(v, where, "a schema must be an object, true or false");
        }
        // $defs first, so a $ref anywhere can name them (resolved at the end).
        if (const Value* d = v.find("$defs")) {
            if (!root) {
                return fail(*d, appendPointer(where, "$defs"), "$defs is supported at the top level only");
            }
            if (d->type != Type::Object) {
                return fail(*d, appendPointer(where, "$defs"), "$defs must be an object");
            }
            for (const auto& member : d->members) {
                const int def = compile(member.second, appendPointer(appendPointer(where, "$defs"), member.first), false);
                if (def < 0) {
                    return -1;
                }
                defs.emplace_back(member.first, def);
            }
        }
        for (const auto& member : v.members) {
            if (!keyword(index, member.first, member.second, appendPointer(where, member.first))) {
                return -1;
            }
        }
        // "then" or "else" without "if" would check nothing: refuse it, like an unknown keyword.
        if (v.find("if") == nullptr) {
            for (const char* name : {"then", "else"}) {
                if (const Value* lonely = v.find(name)) {
                    return fail(*lonely, appendPointer(where, name), std::string(name) + " without if checks nothing (a missing \"if\"?)");
                }
            }
        }
        return index;
    }

    bool resolve()
    {
        for (Node& node : nodes_) {
            if (node.refName.empty()) {
                continue;
            }
            for (const auto& def : defs) {
                if (def.first == node.refName) {
                    node.ref = def.second;
                    break;
                }
            }
            if (node.ref < 0) {
                error = (node.location.empty() ? std::string("(top level)") : node.location) + ": $ref names #/$defs/" + node.refName + ", which doesn't exist";
                return false;
            }
        }
        return true;
    }

private:
    int fail(const Value& at, const std::string& where, const std::string& what)
    {
        if (error.empty()) {
            error = describeField(where, at, what);
        }
        return -1;
    }

    bool failed(const Value& at, const std::string& where, const std::string& what)
    {
        fail(at, where, what);
        return false;
    }

    Node& node(int index) { return nodes_[static_cast<std::size_t>(index)]; }

    bool count(const Value& v, const std::string& where, std::optional<std::size_t>& out)
    {
        if (!isInteger(v) || v.number < 0) {
            return failed(v, where, "must be an integer >= 0");
        }
        out = static_cast<std::size_t>(v.number);
        return true;
    }

    bool number(const Value& v, const std::string& where, std::optional<double>& out)
    {
        if (v.type != Type::Number) {
            return failed(v, where, "must be a number");
        }
        out = v.number;
        return true;
    }

    bool subschema(const Value& v, const std::string& where, int& out)
    {
        out = compile(v, where, false);
        return out >= 0;
    }

    bool keyword(int index, const std::string& name, const Value& v, const std::string& where)
    {
        if (name == "$schema" || name == "$id" || name == "$comment" || name == "title" || name == "description" ||
            name == "default" || name == "examples" || name == "$defs") {
            return true;
        }
        if (name == "type") {
            unsigned types = 0;
            std::vector<const Value*> list;
            if (v.type == Type::String) {
                list.push_back(&v);
            } else if (v.type == Type::Array && !v.items.empty()) {
                for (const Value& item : v.items) {
                    list.push_back(&item);
                }
            } else {
                return failed(v, where, "type must be a type name or a list of them");
            }
            for (const Value* item : list) {
                unsigned bit = 0;
                for (const TypeName& t : kTypeNames) {
                    if (item->type == Type::String && item->text == t.name) {
                        bit = t.bit;
                    }
                }
                if (bit == 0) {
                    return failed(*item, where, "unknown type " + literal(*item));
                }
                types |= bit;
            }
            node(index).types = types;
            return true;
        }
        if (name == "properties") {
            if (v.type != Type::Object) {
                return failed(v, where, "properties must be an object");
            }
            for (const auto& member : v.members) {
                int child = -1;
                if (!subschema(member.second, appendPointer(where, member.first), child)) {
                    return false;
                }
                node(index).properties.emplace_back(member.first, child);
            }
            return true;
        }
        if (name == "required") {
            if (v.type != Type::Array) {
                return failed(v, where, "required must be an array of names");
            }
            for (const Value& item : v.items) {
                if (item.type != Type::String) {
                    return failed(item, where, "required must be an array of names");
                }
                node(index).required.push_back(item.text);
            }
            return true;
        }
        if (name == "additionalProperties") {
            if (v.type == Type::Bool) {
                node(index).additionalFalse = !v.boolean;
                return true;
            }
            int child = -1;
            if (!subschema(v, where, child)) {
                return false;
            }
            node(index).additional = child;
            return true;
        }
        if (name == "items") {
            int child = -1;
            if (!subschema(v, where, child)) {
                return false;
            }
            node(index).items = child;
            return true;
        }
        if (name == "minItems") {
            return count(v, where, node(index).minItems);
        }
        if (name == "maxItems") {
            return count(v, where, node(index).maxItems);
        }
        if (name == "minLength") {
            return count(v, where, node(index).minLength);
        }
        if (name == "maxLength") {
            return count(v, where, node(index).maxLength);
        }
        if (name == "pattern") {
            if (v.type != Type::String) {
                return failed(v, where, "pattern must be a string");
            }
            try {
                node(index).pattern.emplace(v.text, std::regex::ECMAScript);
            } catch (...) {
                return failed(v, where, "pattern is not a valid regular expression");
            }
            node(index).patternText = v.text;
            return true;
        }
        if (name == "enum") {
            if (v.type != Type::Array || v.items.empty()) {
                return failed(v, where, "enum must be a non-empty array");
            }
            node(index).hasEnum = true;
            node(index).enumValues = v.items;
            return true;
        }
        if (name == "const") {
            node(index).hasConst = true;
            node(index).constValue = v;
            return true;
        }
        if (name == "minimum") {
            return number(v, where, node(index).minimum);
        }
        if (name == "maximum") {
            return number(v, where, node(index).maximum);
        }
        if (name == "exclusiveMinimum") {
            return number(v, where, node(index).exclusiveMinimum);
        }
        if (name == "exclusiveMaximum") {
            return number(v, where, node(index).exclusiveMaximum);
        }
        if (name == "allOf") {
            if (v.type != Type::Array || v.items.empty()) {
                return failed(v, where, "allOf must be a non-empty array of schemas");
            }
            for (std::size_t k = 0; k < v.items.size(); ++k) {
                int child = -1;
                if (!subschema(v.items[k], appendPointer(where, k), child)) {
                    return false;
                }
                node(index).allOf.push_back(child);
            }
            return true;
        }
        if (name == "if" || name == "then" || name == "else") {
            int child = -1;
            if (!subschema(v, where, child)) {
                return false;
            }
            (name == "if" ? node(index).ifNode : name == "then" ? node(index).thenNode : node(index).elseNode) = child;
            return true;
        }
        if (name == "$ref") {
            constexpr std::string_view kPrefix = "#/$defs/";
            if (v.type != Type::String || v.text.compare(0, kPrefix.size(), kPrefix) != 0 ||
                v.text.size() == kPrefix.size() || v.text.find('/', kPrefix.size()) != std::string::npos) {
                return failed(v, where, "$ref must be \"#/$defs/<name>\" (only local definitions are supported)");
            }
            node(index).refName = v.text.substr(kPrefix.size());
            return true;
        }
        return failed(v, where, "unknown keyword \"" + name + "\" (not in the subset srxr_config supports; a typo?)");
    }

    std::vector<Node>& nodes_;
};

class Validator {
public:
    Validator(const std::vector<Node>& nodes, std::vector<SchemaError>* errors, std::size_t maxErrors)
        : nodes_(nodes), errors_(errors), maxErrors_(maxErrors)
    {
    }

    // Returns true when v passes. With errors_ null (inside an "if"), stops at the first failure.
    bool check(const Value& v, int index, const std::string& ptr)
    {
        const Node& n = nodes_[static_cast<std::size_t>(index)];
        // Document nesting is capped at 64 by the reader; only a $ref loop in the
        // schema (a definition that refers to itself without going deeper) gets here.
        if (depth_ > kMaxCheckDepth) {
            return report(v, ptr, "the schema refers to itself in a loop here");
        }
        DepthGuard guard(depth_);
        if (n.alwaysFalse) {
            return report(v, ptr, "is not allowed here");
        }
        bool ok = true;
        if (n.ref >= 0) {
            ok = check(v, n.ref, ptr) && ok;
            if (!ok && quiet()) {
                return false;
            }
        }
        if (n.types != 0 && !typeMatches(v, n.types)) {
            std::string what = "must be " + typeNames(n.types) + ", not ";
            what += (v.type == Type::Number && (n.types & kInteger) != 0) ? "a number with a fraction" : toString(v.type);
            return report(v, ptr, what);  // the other keywords would only repeat it
        }
        if (n.hasConst && !sameValue(v, n.constValue)) {
            ok = report(v, ptr, "must be " + literal(n.constValue)) && ok;
        }
        if (n.hasEnum) {
            bool found = false;
            for (const Value& e : n.enumValues) {
                found = found || sameValue(v, e);
            }
            if (!found) {
                std::string what = "must be one of ";
                for (std::size_t k = 0; k < n.enumValues.size(); ++k) {
                    what += (k > 0 ? ", " : "") + literal(n.enumValues[k]);
                }
                ok = report(v, ptr, what) && ok;
            }
        }
        if (!ok && quiet()) {
            return false;
        }
        if (v.type == Type::Number) {
            ok = numberChecks(v, n, ptr) && ok;
        } else if (v.type == Type::String) {
            ok = stringChecks(v, n, ptr) && ok;
        } else if (v.type == Type::Array) {
            ok = arrayChecks(v, n, ptr) && ok;
        } else if (v.type == Type::Object) {
            ok = objectChecks(v, n, ptr) && ok;
        }
        if (!ok && quiet()) {
            return false;
        }
        for (const int child : n.allOf) {
            ok = check(v, child, ptr) && ok;
            if (!ok && quiet()) {
                return false;
            }
        }
        if (n.ifNode >= 0) {
            Validator silent(nodes_, nullptr, 0);
            if (silent.check(v, n.ifNode, ptr)) {
                if (n.thenNode >= 0) {
                    ok = check(v, n.thenNode, ptr) && ok;
                }
            } else if (n.elseNode >= 0) {
                ok = check(v, n.elseNode, ptr) && ok;
            }
        }
        return ok;
    }

private:
    static constexpr int kMaxCheckDepth = 512;
    static constexpr std::size_t kMaxPatternBytes = 1024;
    struct DepthGuard {
        explicit DepthGuard(int& depth) : depth_(depth) { ++depth_; }
        ~DepthGuard() { --depth_; }
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
        int& depth_;
    };

    bool quiet() const { return errors_ == nullptr; }

    static std::string items(std::size_t count) { return std::to_string(count) + (count == 1 ? " item" : " items"); }

    bool report(const Value& at, const std::string& ptr, const std::string& message)
    {
        if (errors_ != nullptr && errors_->size() < maxErrors_) {
            errors_->push_back(SchemaError{ptr, at.line, at.column, message});
        }
        return false;
    }

    static bool typeMatches(const Value& v, unsigned types)
    {
        switch (v.type) {
        case Type::Null: return (types & kNull) != 0;
        case Type::Bool: return (types & kBool) != 0;
        case Type::Number: return (types & kNumber) != 0 || ((types & kInteger) != 0 && isInteger(v));
        case Type::String: return (types & kString) != 0;
        case Type::Array: return (types & kArray) != 0;
        case Type::Object: return (types & kObject) != 0;
        }
        return false;
    }

    bool numberChecks(const Value& v, const Node& n, const std::string& ptr)
    {
        bool ok = true;
        if (n.minimum && !(v.number >= *n.minimum)) {
            ok = report(v, ptr, "must be >= " + formatNumber(*n.minimum)) && ok;
        }
        if (n.maximum && !(v.number <= *n.maximum)) {
            ok = report(v, ptr, "must be <= " + formatNumber(*n.maximum)) && ok;
        }
        if (n.exclusiveMinimum && !(v.number > *n.exclusiveMinimum)) {
            ok = report(v, ptr, "must be > " + formatNumber(*n.exclusiveMinimum)) && ok;
        }
        if (n.exclusiveMaximum && !(v.number < *n.exclusiveMaximum)) {
            ok = report(v, ptr, "must be < " + formatNumber(*n.exclusiveMaximum)) && ok;
        }
        return ok;
    }

    bool stringChecks(const Value& v, const Node& n, const std::string& ptr)
    {
        bool ok = true;
        const std::size_t length = codePoints(v.text);
        if (n.minLength && length < *n.minLength) {
            ok = report(v, ptr, *n.minLength == 1 ? std::string("must not be empty")
                                                  : "must be at least " + std::to_string(*n.minLength) + " characters") && ok;
        }
        bool tooLong = false;
        if (n.maxLength && length > *n.maxLength) {
            tooLong = true;
            ok = report(v, ptr, "must be at most " + std::to_string(*n.maxLength) + " characters") && ok;
        }
        // std::regex is recursive in MSVC's library and can overflow the stack on a long
        // string, inside the game process: no pattern on a string that already failed
        // maxLength or is longer than kMaxPatternBytes; such a string fails the pattern.
        if (n.pattern && !tooLong && v.text.size() > kMaxPatternBytes) {
            ok = report(v, ptr, "is longer than " + std::to_string(kMaxPatternBytes) + " bytes, the most a pattern is checked on") && ok;
        } else if (n.pattern && !tooLong) {
            bool match = false;
            try {
                match = std::regex_search(v.text, *n.pattern);
            } catch (...) {
                match = false;
            }
            if (!match) {
                ok = report(v, ptr, "must match the pattern " + n.patternText) && ok;
            }
        }
        return ok;
    }

    bool arrayChecks(const Value& v, const Node& n, const std::string& ptr)
    {
        bool ok = true;
        if (n.minItems && v.items.size() < *n.minItems) {
            ok = report(v, ptr, "must have at least " + items(*n.minItems) + ", not " + std::to_string(v.items.size())) && ok;
        }
        if (n.maxItems && v.items.size() > *n.maxItems) {
            ok = report(v, ptr, "must have at most " + items(*n.maxItems) + ", not " + std::to_string(v.items.size())) && ok;
        }
        if (n.items >= 0) {
            for (std::size_t k = 0; k < v.items.size(); ++k) {
                ok = check(v.items[k], n.items, appendPointer(ptr, k)) && ok;
                if (!ok && quiet()) {
                    return false;
                }
            }
        }
        return ok;
    }

    bool objectChecks(const Value& v, const Node& n, const std::string& ptr)
    {
        bool ok = true;
        for (const std::string& name : n.required) {
            if (v.find(name) == nullptr) {
                ok = report(v, appendPointer(ptr, name), "is missing (a required field)") && ok;
                if (quiet()) {
                    return false;
                }
            }
        }
        for (const auto& member : v.members) {
            int child = -1;
            for (const auto& property : n.properties) {
                if (property.first == member.first) {
                    child = property.second;
                    break;
                }
            }
            const std::string memberPtr = appendPointer(ptr, member.first);
            if (child >= 0) {
                ok = check(member.second, child, memberPtr) && ok;
            } else if (n.additional >= 0) {
                ok = check(member.second, n.additional, memberPtr) && ok;
            } else if (n.additionalFalse) {
                std::string known;
                for (const auto& property : n.properties) {
                    known += (known.empty() ? "" : ", ") + property.first;
                }
                ok = report(member.second, memberPtr,
                            "is not a known field" + (known.empty() ? std::string() : " (known: " + known + ")")) && ok;
            }
            if (!ok && quiet()) {
                return false;
            }
        }
        return ok;
    }

    const std::vector<Node>& nodes_;
    std::vector<SchemaError>* errors_;
    std::size_t maxErrors_;
    int depth_ = 0;
};

}  // namespace

struct Schema::Compiled {
    std::vector<Node> nodes;  // nodes[0] is the root
};

std::string appendPointer(const std::string& pointer, std::string_view name)
{
    std::string out = pointer + "/";
    for (const char c : name) {
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else {
            out += c;
        }
    }
    return out;
}

std::string appendPointer(const std::string& pointer, std::size_t index)
{
    return pointer + "/" + std::to_string(index);
}

std::string describeField(const std::string& pointer, const Value& at, const std::string& message)
{
    std::string out = pointer.empty() ? std::string("(top level)") : pointer;
    if (at.line > 0) {
        out += " (line " + std::to_string(at.line) + " column " + std::to_string(at.column) + ")";
    }
    return out + ": " + message;
}

std::string SchemaError::toString() const
{
    Value at;
    at.line = line;
    at.column = column;
    return describeField(pointer, at, message);
}

Schema::Schema() = default;
Schema::~Schema() = default;
Schema::Schema(Schema&&) noexcept = default;
Schema& Schema::operator=(Schema&&) noexcept = default;

bool Schema::load(std::string_view schemaText, std::string& error)
{
    compiled_.reset();
    const ParseResult parsed = parse(schemaText);
    if (!parsed.ok) {
        error = "the schema is not valid JSON: " + parsed.error;
        return false;
    }
    auto compiled = std::make_unique<Compiled>();
    Compiler compiler(compiled->nodes);
    if (compiler.compile(parsed.value, "", true) < 0 || !compiler.resolve()) {
        error = "the schema is refused: " + compiler.error;
        return false;
    }
    compiled_ = std::move(compiled);
    return true;
}

bool Schema::loaded() const { return compiled_ != nullptr; }

bool Schema::validate(const Value& document, std::vector<SchemaError>& errors, std::size_t maxErrors) const
{
    errors.clear();
    if (!compiled_) {
        errors.push_back(SchemaError{"", document.line, document.column, "no schema loaded to check against"});
        return false;
    }
    Validator validator(compiled_->nodes, &errors, maxErrors == 0 ? 1 : maxErrors);
    return validator.check(document, 0, "");
}

}  // namespace srxr::config::json
