// 作者：YJ
// 修改时间：2026-12-14

#include "VICore/VIProjectManager.h"

#include <iostream>
#include <stdexcept>

namespace {
using namespace vi::core;

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template <class Exception, class Action>
void expectError(Action action) {
    try {
        action();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error("Missing expected exception");
}

template <class T>
void scalar(VIVariableManager& variables, VITypeId type, T initial, T updated) {
    auto& base = variables.create(std::to_string(static_cast<int>(type)), type, initial);
    auto& value = dynamic_cast<VIBasicVariant<T>&>(base);
    auto id = value.id();
    check(value.type() == type && value.value == initial && value.data == &value.value,
          "Wrong scalar type or initial value");
    variables.setValue(id, updated);
    check(variables.find(id) == &value && value.value == updated && value.data == &value.value,
          "Scalar update broke binding");
}

void supportedTypes() {
    VITask task;
    auto& vars = task.variables();
    auto& unknown = vars.create("empty", VITypeId::Unknown);
    check(unknown.id() && unknown.name() == "empty" && unknown.type() == VITypeId::Unknown &&
          !unknown.data && !unknown.byte_length(), "Named Unknown");
    scalar<std::int8_t>(vars, VITypeId::Int8, -1, -128);
    scalar<std::uint8_t>(vars, VITypeId::UInt8, 1, 255);
    scalar<std::int16_t>(vars, VITypeId::Int16, -2, -32768);
    scalar<std::uint16_t>(vars, VITypeId::UInt16, 2, 65535);
    scalar<std::int32_t>(vars, VITypeId::Int32, -3, -4);
    scalar<std::uint32_t>(vars, VITypeId::UInt32, 3, 4);
    scalar<std::int64_t>(vars, VITypeId::Int64, -5, INT64_MIN);
    scalar<std::uint64_t>(vars, VITypeId::UInt64, 5, UINT64_MAX);
    scalar<float>(vars, VITypeId::Float, 1.5f, 3.5f);
    scalar<double>(vars, VITypeId::Double, -1.25, 8.25);
    scalar<bool>(vars, VITypeId::Bool, false, true);
    scalar<char>(vars, VITypeId::Char, 'a', 'z');

    auto& text = dynamic_cast<VIStringVariant&>(vars.create("text", VITypeId::String));
    vars.setValue(text.id(), std::string("a\0b", 3));
    check(text.value() == std::string_view("a\0b", 3) && text.data == text.value().data(),
          "String with embedded zero");
    auto& bytes = dynamic_cast<VIComplexVariant&>(vars.create("bytes", VITypeId::Struct));
    vars.setValue(bytes.id(), VIComplexVariant::Bytes{0, 8, 255});
    check(bytes.bytes.size() == 3 && bytes.bytes.back() == 255 && bytes.data == &bytes.bytes,
          "Struct payload");
    auto& mode = dynamic_cast<VIEnumVariant&>(vars.create("mode", VITypeId::Enum));
    vars.setValue(mode.id(), VIVariableManager::EnumOptions{{"stop", "run"}, {-1, 7}, 1});
    check(mode.alias() == "run" && mode.value() == 7 && mode.data == &mode.values()[1],
          "Enum options and selected value");
    expectError<std::invalid_argument>([&] {
        vars.setValue(mode.id(), VIVariableManager::EnumOptions{{"bad"}, {}, 0});
    });
    check(mode.value() == 7, "Failed update changed enum");

    auto& array = dynamic_cast<VIArrayVariant&>(vars.create("items", VITypeId::Array));
    VIArrayVariant::Elements elements;
    elements.push_back(std::make_unique<VIStringVariant>(1, "child", "abc"));
    vars.setValue(array.id(), std::move(elements));
    check(array.at(0).parent == &array && array.byte_length() == 3, "Array parent link");
    auto nested = std::make_unique<VIArrayVariant>(2, "nested");
    nested->append(std::make_unique<VIComplexVariant>(3, "bad", VITypeId::Custom));
    VIArrayVariant::Elements unsupported;
    unsupported.push_back(std::move(nested));
    expectError<std::invalid_argument>([&] { vars.setValue(array.id(), std::move(unsupported)); });
    check(array.size() == 1 && array.at(0).parent == &array, "Failed update changed array");
    check(vars.size() == 17 && vars.list().front() == &unknown, "All non-custom types");
    for (const auto* item : vars.list()) {
        check(item->isTaskVariable() && !item->isProjectVariable() && item->taskId() == task.id(),
              "Task ownership after value update");
    }
}

void validationAndLookup() {
    VIVariableManager vars;
    auto& variable = vars.create("speed", VITypeId::Int32, std::int32_t{42});
    const auto id = variable.id();
    vars.create("taken", VITypeId::Bool);
    expectError<std::invalid_argument>([&] { vars.create("custom", VITypeId::Custom); });
    expectError<std::invalid_argument>([&] { vars.create("bad", static_cast<VITypeId>(999)); });
    expectError<std::invalid_argument>([&] { vars.create("", VITypeId::String); });
    expectError<std::invalid_argument>([&] { vars.create("speed", VITypeId::Double); });
    expectError<std::invalid_argument>([&] { vars.rename(id, "taken"); });
    expectError<std::invalid_argument>([&] { vars.setValue(id, 1.5); });
    check(vars.size() == 2 && *static_cast<std::int32_t*>(variable.data) == 42, "Invalid edit");
    vars.rename(id, "rpm");
    const auto& view = vars;
    check(!view.find("speed") && view.find("rpm") == &variable && view.find(id) == &variable,
          "Rename broke lookup");
    vars.remove(id);
    check(!vars.find(id) && !vars.find("rpm"), "Delete");
    expectError<std::out_of_range>([&] { vars.remove(id); });
    check(vars.create("rpm", VITypeId::Float).id() != id, "Reused deleted ID");
}

class Probe final : public VINode {
public:
    void initialize() override {}
    void preProcess() override {}
    void run() override {
        auto& vars = *static_cast<VIVariableManager*>(getNodeArg()->userContext);
        expectError<std::logic_error>([&] { vars.remove(getOutput(0)->id()); });
    }
    void stop() override {}
    void postProcess() override {}
    void release() override {}
};

const VINode& probe(VITask& task, VIVariableManager& vars) {
    VINodeArgs args{"probe", "n"};
    args.userContext = &vars;
    return task.createNode(std::move(args), []() -> VINode* { return new Probe; },
                           [](VINode* node) { delete node; });
}

void scopesAndBindings() {
    VIProjectManager manager;
    manager.createProject("one");
    auto& project = manager.requireProject();
    const auto aId = project.createTask("a");
    const auto bId = project.createTask("b");
    auto& a = project.task(aId);
    auto& b = project.task(bId);
    auto& shared = project.variables().create("value", VITypeId::Int32);
    auto& local = a.variables().create("value", VITypeId::Int32);
    auto& other = b.variables().create("value", VITypeId::Int32);
    check(shared.isProjectVariable() && !shared.isTaskVariable() && shared.taskId().empty(),
          "Project variable origin");
    check(a.id() == aId && local.taskId() == a.id() && other.taskId() == bId &&
          local.isTaskVariable() && !local.isProjectVariable(), "Task variable origin");
    check(&local != &other && &shared != &local && a.variables().find("value") == &local,
          "Same names must be isolated");
    const auto& left = probe(a, project.variables());
    const auto& right = probe(b, b.variables());
    auto* original = left.getOutput(0);
    auto* originalInput = right.getInput(255);
    check(!original->isProjectVariable() && !original->isTaskVariable() &&
          original->taskId().empty(), "Default slot must be unscoped");
    a.bindOutput("n", 0, &shared);
    a.bindInput("n", 0, &local);
    b.bindInput("n", 255, &shared);
    b.bindOutput("n", 0, &other);
    VIBasicVariant<std::int32_t> external(shared.id(), shared.name(), 0);
    VIVariableManager unrelated;
    auto& outside = unrelated.create("value", VITypeId::Int32);
    auto reject = [&](VIVariant& variable) {
        expectError<std::invalid_argument>([&] { b.bindInput("n", 255, &variable); });
        expectError<std::invalid_argument>([&] { b.bindOutput("n", 0, &variable); });
        check(right.getInput(255) == &shared && right.getOutput(0) == &other,
              "Invalid source must not change either binding");
    };
    reject(external);
    reject(outside);
    reject(local);
    reject(*original);
    reject(const_cast<VIVariant&>(*originalInput));
    using Int = VIBasicVariant<std::int32_t>;
    auto& target = dynamic_cast<Int&>(other);
    Int copy(target);
    check(copy.scope() == VIVariant::Scope::Unscoped && copy.taskId().empty(),
          "Copy inherited task ownership");
    reject(copy);
    const auto targetId = target.id();
    b.variables().rename(targetId, "renamed");
    target = dynamic_cast<Int&>(shared);
    check(target.name() == "renamed" && target.id() == targetId && target.taskId() == bId,
          "Assignment changed destination identity");
    Int moved(std::move(target));
    check(moved.scope() == VIVariant::Scope::Unscoped && target.name() == "renamed" &&
          target.taskId() == bId, "Move transferred task ownership");
    reject(moved);
    VITask standalone;
    const auto& independent = probe(standalone, standalone.variables());
    auto& own = standalone.variables().create("value", VITypeId::Int32);
    check(!standalone.id().empty() && own.taskId() == standalone.id(), "Standalone task ID");
    standalone.bindOutput("n", 0, &own);
    expectError<std::invalid_argument>([&] { standalone.bindOutput("n", 0, &shared); });
    check(independent.getOutput(0) == &own, "Standalone task must use its own variables");
    auto& array = dynamic_cast<VIArrayVariant&>(a.variables().create("items", VITypeId::Array));
    array.append(std::make_unique<VIStringVariant>(1, "child", "abc"));
    expectError<std::invalid_argument>([&] { a.bindInput("n", 1, &array.at(0)); });
    project.variables().setValue(shared.id(), std::int32_t{17});
    project.variables().rename(shared.id(), "shared");
    check(shared.isProjectVariable() && shared.taskId().empty(), "Project origin after edit");
    check(left.getOutput(0) == &shared && right.getInput(255) == &shared &&
          *static_cast<std::int32_t*>(right.getInput(255)->data) == 17, "Shared binding");
    VITaskRunner runner;
    project.run(runner, false);
    manager.createProject("two");
    check(!manager.requireProject().variables().find("shared"), "Project isolation");
    auto& foreign = manager.requireProject().variables().create("value", VITypeId::Bool);
    reject(foreign);
    const auto foreignId = manager.requireProject().createTask("b");
    auto& foreignLocal = manager.requireProject().task(foreignId).variables().create("renamed", VITypeId::Int32);
    check(foreignLocal.taskId() != other.taskId() && foreignLocal.id() == other.id(),
          "Same name in another project must have a distinct task UUID");
    reject(foreignLocal);
    expectError<std::invalid_argument>([&] { a.bindOutput("n", 0, &foreign); });
    check(left.getOutput(0) == &shared && right.getInput(255) == &shared,
          "Rejected binding changed the slot");
    a.variables().remove(local.id());
    check(left.getInput(0)->type() == VITypeId::Unknown && right.getOutput(0) == &other,
          "Delete task variable");
    project.variables().remove(shared.id());
    check(left.getOutput(0) == original && right.getInput(255) == originalInput &&
          right.getOutput(0) == &other, "Restore defaults across tasks");
    project.removeTask(bId);
    const auto newId = project.createTask("b");
    check(newId != bId && !project.task(newId).variables().size(), "Removed task variables survived");
}
}

int main() {
    try {
        supportedTypes();
        validationAndLookup();
        scopesAndBindings();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
