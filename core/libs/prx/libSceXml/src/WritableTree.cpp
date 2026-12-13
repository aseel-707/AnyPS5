#include "prx/libSceXml/src/WritableTree.hpp"

#include "prx/libSceXml/src/AttributeList.hpp"
#include "prx/libSceXml/src/DomReader.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace XmlDom {

namespace {

constexpr int ErrorInvalidParameter = static_cast<int>(0x80850003);

bool IsElementType(std::uint32_t type) {
    return type == NodeTypeElement || type == NodeTypeCreatedElement || type == NodeTypePredElement;
}

bool IsSkippedTextType(std::uint32_t type) {
    return (~type & 7u) == 0;
}

}

struct WritableTree::NodeRollback {
    WritableTree& tree;
    std::vector<DomNode*> created;
    bool committed = false;

    explicit NodeRollback(WritableTree& target) : tree(target) {}

    DomNode* Create(std::uint32_t type) {
        if (created.size() == created.capacity()) {
            const std::size_t current = created.capacity();
            const std::size_t next = current == 0 ? 16 : (current <= created.max_size() / 2 ? current * 2 : created.max_size());
            created.reserve(next);
        }
        DomNode* node = tree.CreateNode(type);
        created.push_back(node);
        return node;
    }

    void Commit() noexcept {
        committed = true;
    }

    ~NodeRollback() noexcept {
        if (committed) return;
        for (std::size_t i = created.size(); i-- > 0;) {
            tree.EraseOwnedNode(created[i]);
        }
    }
};

DomNode* WritableTree::ConvertSingleNode(NodeRollback& rollback, const Reader& reader, std::uint64_t current) {
    const std::uint32_t type = reader.NodeType(current);
    DomNode* node = rollback.Create(type);
    if (IsElementType(type)) {
        const char* name = reader.NodeName(current);
        if (name != nullptr) node->name = name;
        SeenOffsets seenAttributes;
        for (std::uint64_t attr = reader.FirstAttribute(current); attr != 0; attr = reader.NextAttribute(attr)) {
            if (!seenAttributes.Insert(attr)) throw std::logic_error("libSceXml: an attribute cycle was not measured");
            DomNode* attrNode = rollback.Create(NodeTypeAttribute);
            const char* attrName = reader.AttributeName(attr);
            const char* attrValue = reader.AttributeValue(attr);
            if (attrName != nullptr) attrNode->name = attrName;
            if (attrValue != nullptr) attrNode->value = attrValue;
            attrNode->parent = node;
            node->attributes.push_back(attrNode);
        }
    } else if (type == NodeTypeText) {
        const char* text = reader.Text(current);
        if (text != nullptr) node->value = text;
    } else if (IsSkippedTextType(type)) {
        const char* skipped = reader.SkippedText(current);
        if (skipped != nullptr) node->value = skipped;
    } else if ((type & 0x0fu) == NodeTypeEntity) {
        node->entityType = reader.EntityType(current);
        const char* entity = reader.Entity(current);
        if (entity != nullptr) {
            node->hasEntityText = true;
            node->entityText = entity;
        }
    }
    return node;
}

DomNode* WritableTree::CloneSingleNode(NodeRollback& rollback, const DomNode* src) {
    DomNode* dst = rollback.Create(src->type);
    dst->name = src->name;
    dst->value = src->value;
    dst->entityType = src->entityType;
    dst->hasEntityText = src->hasEntityText;
    dst->entityText = src->entityText;
    dst->attributes.reserve(src->attributes.size());
    for (const DomNode* attr : src->attributes) {
        DomNode* clonedAttr = rollback.Create(NodeTypeAttribute);
        clonedAttr->name = attr->name;
        clonedAttr->value = attr->value;
        clonedAttr->parent = dst;
        dst->attributes.push_back(clonedAttr);
    }
    return dst;
}

void WritableTree::EraseOwnedNode(const DomNode* node) noexcept {
    owned.Erase(node);
}

void WritableTree::ConvertSubtree(NodeRollback& rollback, const Reader& reader, DomNode* parent, std::uint64_t offset, SeenOffsets& seenNodes) {
    for (std::uint64_t current = offset; current != 0; current = reader.Sibling(current)) {
        if (!seenNodes.Insert(current)) throw std::logic_error("libSceXml: a node cycle was not measured");
        DomNode* node = ConvertSingleNode(rollback, reader, current);
        node->parent = parent;
        parent->children.push_back(node);
        const std::uint64_t child = reader.FirstChild(current);
        if (child != 0) ConvertSubtree(rollback, reader, node, child, seenNodes);
    }
}

DomNode* WritableTree::FlatNodeOwnerTable::Find(const DomNode* key) const noexcept {
    if (slots.empty() || key == nullptr) return nullptr;
    const std::size_t mask = slots.size() - 1;
    std::size_t index = Hash(key) & mask;
    for (;;) {
        const DomNode* cur = slots[index].get();
        if (cur == key) return slots[index].get();
        if (cur == nullptr) return nullptr;
        index = (index + 1) & mask;
    }
}

void WritableTree::FlatNodeOwnerTable::Reserve(std::size_t capacity) {
    std::vector<std::unique_ptr<DomNode>> grown(capacity);
    const std::size_t mask = capacity - 1;
    for (auto& slot : slots) {
        if (!slot) continue;
        std::size_t index = Hash(slot.get()) & mask;
        while (grown[index] != nullptr) index = (index + 1) & mask;
        grown[index] = std::move(slot);
    }
    slots = std::move(grown);
}

void WritableTree::FlatNodeOwnerTable::Insert(std::unique_ptr<DomNode> node) {
    if (!node) return;
    if ((count + 1) * 10 >= slots.size() * 7) Reserve(slots.empty() ? 32 : slots.size() * 2);
    const std::size_t mask = slots.size() - 1;
    std::size_t index = Hash(node.get()) & mask;
    while (slots[index] != nullptr) index = (index + 1) & mask;
    slots[index] = std::move(node);
    ++count;
}

bool WritableTree::FlatNodeOwnerTable::Erase(const DomNode* key) noexcept {
    if (slots.empty() || key == nullptr) return false;
    const std::size_t mask = slots.size() - 1;
    std::size_t index = Hash(key) & mask;
    for (;;) {
        const DomNode* cur = slots[index].get();
        if (cur == nullptr) return false;
        if (cur == key) break;
        index = (index + 1) & mask;
    }
    --count;
    std::unique_ptr<DomNode> removed = std::move(slots[index]);
    std::size_t hole = index;
    for (;;) {
        index = (index + 1) & mask;
        if (!slots[index]) {
            (void)removed;
            return true;
        }
        const std::size_t ideal = Hash(slots[index].get()) & mask;
        if (((hole - ideal) & mask) < ((index - ideal) & mask)) {
            slots[hole] = std::move(slots[index]);
            hole = index;
        }
    }
}

WritableTree::WritableTree() {
    docRoot = CreateNode(NodeTypeDocument);
}

std::unique_ptr<WritableTree> WritableTree::FromBuffers(const Buffers& buffers) {
    auto tree = std::make_unique<WritableTree>();
    if (buffers.nodes.empty()) return tree;
    const Reader reader(buffers);
    if (const std::uint64_t meta = reader.XmlMeta(); meta != 0) {
        DomNode* metaNode = tree->CreateNode(reader.NodeType(meta));
        const char* skipped = reader.SkippedText(meta);
        if (skipped != nullptr) metaNode->value = skipped;
        tree->xmlMeta = metaNode;
    }
    const std::uint64_t root = reader.Root();
    if (root == 0) return tree;
    const std::uint64_t maxOffset = buffers.nodes.size() + 2;
    SeenOffsets seenNodes(maxOffset);
    NodeRollback rollback(*tree);
    ConvertSubtree(rollback, reader, tree->docRoot, root, seenNodes);
    rollback.Commit();
    return tree;
}

DomNode* WritableTree::DocRoot() const {
    return docRoot;
}

DomNode* WritableTree::Root() const {
    if (docRoot == nullptr) return nullptr;
    for (DomNode* child : docRoot->children) {
        if (!IsSkippedText(child)) return child;
    }
    return nullptr;
}

DomNode* WritableTree::XmlMeta() const {
    return xmlMeta;
}

DomNode* WritableTree::Resolve(const void* pointer) const {
    if (pointer == nullptr) return nullptr;
    return owned.Find(static_cast<const DomNode*>(pointer));
}

DomNode* WritableTree::CreateNode(std::uint32_t type) {
    auto node = std::make_unique<DomNode>();
    node->type = type;
    DomNode* raw = node.get();
    owned.Insert(std::move(node));
    return raw;
}

DomNode* WritableTree::CreateElement(std::string name, const std::vector<Attribute>* attributes, const std::string* text, int& status) {
    if (attributes != nullptr) {
        std::vector<std::pair<std::string, std::string>> uniqueAttrs;
        for (const Attribute& entry : *attributes) {
            if (entry.name.empty()) {
                status = ErrorInvalidParameter;
                return nullptr;
            }
            bool updated = false;
            for (auto& existing : uniqueAttrs) {
                if (existing.first == entry.name) {
                    existing.second = entry.value;
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                if (uniqueAttrs.size() >= MaxElementAttributes) {
                    status = ErrorTooManyAttributes;
                    return nullptr;
                }
                uniqueAttrs.emplace_back(entry.name, entry.value);
            }
        }
        DomNode* element = CreateNode(NodeTypeCreatedElement);
        element->name = std::move(name);
        for (auto& entry : uniqueAttrs) {
            DomNode* attr = CreateNode(NodeTypeAttribute);
            attr->name = std::move(entry.first);
            attr->value = std::move(entry.second);
            attr->parent = element;
            element->attributes.push_back(attr);
        }
        if (text != nullptr && !text->empty()) {
            DomNode* textNode = CreateText(*text);
            textNode->parent = element;
            element->children.push_back(textNode);
        }
        status = 0;
        return element;
    }
    DomNode* element = CreateNode(NodeTypeCreatedElement);
    element->name = std::move(name);
    if (text != nullptr && !text->empty()) {
        DomNode* textNode = CreateText(*text);
        textNode->parent = element;
        element->children.push_back(textNode);
    }
    status = 0;
    return element;
}

DomNode* WritableTree::CreateText(std::string text) {
    DomNode* node = CreateNode(NodeTypeText);
    node->value = std::move(text);
    return node;
}

DomNode* WritableTree::CloneSubtreeFromTree(const WritableTree&, const DomNode* sourceNode) {
    if (sourceNode == nullptr) return nullptr;
    NodeRollback rollback(*this);
    DomNode* root = CloneSingleNode(rollback, sourceNode);
    std::vector<std::pair<const DomNode*, DomNode*>> stack;
    stack.emplace_back(sourceNode, root);
    while (!stack.empty()) {
        const auto [src, dst] = stack.back();
        stack.pop_back();
        dst->children.reserve(src->children.size());
        for (const DomNode* child : src->children) {
            DomNode* clonedChild = CloneSingleNode(rollback, child);
            clonedChild->parent = dst;
            dst->children.push_back(clonedChild);
            if (!child->children.empty()) stack.emplace_back(child, clonedChild);
        }
    }
    rollback.Commit();
    return root;
}

DomNode* WritableTree::CloneSubtreeFromBuffers(const Buffers& buffers, std::uint64_t offset) {
    if (buffers.nodes.empty() || offset == 0) return nullptr;
    const Reader reader(buffers);
    const std::uint64_t maxOffset = buffers.nodes.size() + 2;
    SeenOffsets seenNodes(maxOffset);
    seenNodes.Insert(offset);
    NodeRollback rollback(*this);
    DomNode* root = ConvertSingleNode(rollback, reader, offset);
    std::vector<std::pair<std::uint64_t, DomNode*>> stack;
    if (const std::uint64_t firstChild = reader.FirstChild(offset); firstChild != 0) {
        stack.emplace_back(firstChild, root);
    }
    while (!stack.empty()) {
        const auto [childOffset, dstParent] = stack.back();
        stack.pop_back();
        for (std::uint64_t current = childOffset; current != 0; current = reader.Sibling(current)) {
            if (!seenNodes.Insert(current)) throw std::logic_error("libSceXml: a node cycle was not measured");
            DomNode* cloned = ConvertSingleNode(rollback, reader, current);
            cloned->parent = dstParent;
            dstParent->children.push_back(cloned);
            if (const std::uint64_t grandChild = reader.FirstChild(current); grandChild != 0) {
                stack.emplace_back(grandChild, cloned);
            }
        }
    }
    rollback.Commit();
    return root;
}

bool WritableTree::IsElement(const DomNode* node) const {
    return node != nullptr && IsElementType(node->type);
}

bool WritableTree::IsContainer(const DomNode* node) const {
    return node != nullptr && (node->type == NodeTypeDocument || IsElementType(node->type));
}

bool WritableTree::IsSkippedText(const DomNode* node) const {
    return node != nullptr && IsSkippedTextType(node->type);
}

bool WritableTree::IsAncestor(const DomNode* ancestor, const DomNode* descendant) const {
    for (const DomNode* current = descendant; current != nullptr; current = current->parent) {
        if (current == ancestor) return true;
    }
    return false;
}

bool WritableTree::CanAcceptChild(const DomNode* parent, const DomNode* child) const {
    if (parent == nullptr || child == nullptr) return false;
    if (child == docRoot || child == xmlMeta || child->type == NodeTypeAttribute) return false;
    if (IsAncestor(child, parent)) return false;
    if (parent->type == NodeTypeDocument) {
        if (IsElementType(child->type)) {
            for (const DomNode* existing : parent->children) {
                if (existing != child && IsElementType(existing->type)) return false;
            }
            return true;
        }
        return IsSkippedTextType(child->type);
    }
    if (IsElementType(parent->type)) {
        return IsElementType(child->type) || child->type == NodeTypeText || IsSkippedTextType(child->type) || (child->type & 0x0fu) == NodeTypeEntity;
    }
    return false;
}

void WritableTree::Detach(DomNode* node) noexcept {
    if (node == nullptr || node->parent == nullptr) return;
    auto& list = node->type == NodeTypeAttribute ? node->parent->attributes : node->parent->children;
    const auto it = std::find(list.begin(), list.end(), node);
    if (it != list.end()) list.erase(it);
    node->parent = nullptr;
}

bool WritableTree::InsertBefore(DomNode* parent, DomNode* refChild, DomNode* child, int& status) {
    if (parent == nullptr || child == nullptr) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (!CanAcceptChild(parent, child)) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (refChild == nullptr) {
        return AppendChild(parent, child, status);
    }
    if (refChild->parent != parent || std::find(parent->children.begin(), parent->children.end(), refChild) == parent->children.end()) {
        status = StatusNodeNotFound;
        return false;
    }
    if (refChild == child) {
        status = 0;
        return true;
    }
    if (child->parent != nullptr) Detach(child);
    const auto it = std::find(parent->children.begin(), parent->children.end(), refChild);
    parent->children.insert(it, child);
    child->parent = parent;
    status = 0;
    return true;
}

bool WritableTree::InsertAfter(DomNode* parent, DomNode* refChild, DomNode* child, int& status) {
    if (parent == nullptr || child == nullptr) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (!CanAcceptChild(parent, child)) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (refChild != nullptr) {
        if (refChild == child) {
            status = ErrorInvalidParameter;
            return false;
        }
        if (refChild->parent != parent) {
            status = StatusNodeNotFound;
            return false;
        }
    }
    if (child->parent != nullptr) Detach(child);
    if (refChild == nullptr) {
        parent->children.insert(parent->children.begin(), child);
    } else {
        const auto it = std::find(parent->children.begin(), parent->children.end(), refChild);
        if (it == parent->children.end()) {
            status = StatusNodeNotFound;
            return false;
        }
        parent->children.insert(it + 1, child);
    }
    child->parent = parent;
    status = 0;
    return true;
}

bool WritableTree::AppendChild(DomNode* parent, DomNode* child, int& status) {
    if (parent == nullptr || child == nullptr) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (!CanAcceptChild(parent, child)) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (child->parent != nullptr) Detach(child);
    parent->children.push_back(child);
    child->parent = parent;
    status = 0;
    return true;
}

bool WritableTree::RemoveChild(DomNode* child, DomNode* parent, int& status) {
    if (child == nullptr || parent == nullptr) {
        status = ErrorInvalidParameter;
        return false;
    }
    if (child->parent != parent) {
        status = StatusNodeNotFound;
        return false;
    }
    Detach(child);
    status = 0;
    return true;
}

void WritableTree::EraseAttributes(DomNode* node) noexcept {
    for (DomNode* attr : node->attributes) {
        owned.Erase(attr);
    }
    node->attributes.clear();
}

void WritableTree::DeleteSubtree(DomNode* node) noexcept {
    if (node == nullptr || node == docRoot || node == xmlMeta) return;
    Detach(node);
    DomNode* current = node;
    while (current != nullptr) {
        if (!current->children.empty()) {
            DomNode* child = current->children.back();
            current->children.pop_back();
            child->parent = current;
            current = child;
            continue;
        }
        DomNode* parent = current->parent;
        EraseAttributes(current);
        owned.Erase(current);
        current = parent;
    }
}

DomNode* WritableTree::FirstChild(const DomNode* node) const {
    if (node == nullptr || node->children.empty()) return nullptr;
    if (node == docRoot) return Root();
    return node->children.front();
}

DomNode* WritableTree::LastChild(const DomNode* node) const {
    if (node == nullptr || node->children.empty()) return nullptr;
    if (node == docRoot) {
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) {
            if (!IsSkippedText(*it)) return *it;
        }
        return nullptr;
    }
    return node->children.back();
}

DomNode* WritableTree::NextSibling(const DomNode* node) const {
    if (node == nullptr || node->parent == nullptr || node->type == NodeTypeAttribute) return nullptr;
    const auto& siblings = node->parent->children;
    const auto it = std::find(siblings.begin(), siblings.end(), node);
    if (it == siblings.end() || it + 1 == siblings.end()) return nullptr;
    return *(it + 1);
}

DomNode* WritableTree::Parent(const DomNode* node, int& status) const {
    status = 0;
    if (node == nullptr || node->type == NodeTypeAttribute) {
        status = StatusNodeNotFound;
        return nullptr;
    }
    if (node == docRoot || node->parent == docRoot) return nullptr;
    if (node->parent == nullptr) {
        status = StatusNodeNotFound;
        return nullptr;
    }
    return node->parent;
}

DomNode* WritableTree::FirstAttribute(const DomNode* node) const {
    if (!IsElement(node) || node->attributes.empty()) return nullptr;
    return node->attributes.front();
}

DomNode* WritableTree::NextAttribute(const DomNode* attribute) const {
    if (attribute == nullptr || attribute->type != NodeTypeAttribute || attribute->parent == nullptr) return nullptr;
    const auto& attributes = attribute->parent->attributes;
    const auto it = std::find(attributes.begin(), attributes.end(), attribute);
    if (it == attributes.end() || it + 1 == attributes.end()) return nullptr;
    return *(it + 1);
}

const char* WritableTree::NodeName(const DomNode* node) const {
    if (node == nullptr) return nullptr;
    if (IsElementType(node->type)) return node->name.c_str();
    if (node->type == NodeTypeText || IsSkippedTextType(node->type)) return node->value.c_str();
    return nullptr;
}

const char* WritableTree::Text(const DomNode* node) const {
    if (node == nullptr || node->type != NodeTypeText) return nullptr;
    return node->value.c_str();
}

const char* WritableTree::SkippedText(const DomNode* node) const {
    if (node == nullptr || !IsSkippedTextType(node->type)) return nullptr;
    return node->value.c_str();
}

const char* WritableTree::AttributeName(const DomNode* attribute) const {
    if (attribute == nullptr || attribute->type != NodeTypeAttribute) return nullptr;
    return attribute->name.c_str();
}

const char* WritableTree::AttributeValue(const DomNode* attribute) const {
    if (attribute == nullptr || attribute->type != NodeTypeAttribute) return nullptr;
    return attribute->value.c_str();
}

const char* WritableTree::Entity(const DomNode* node) const {
    if (node == nullptr || (node->type & 0x0fu) != NodeTypeEntity || !node->hasEntityText) return nullptr;
    return node->entityText.c_str();
}

const char* WritableTree::FindAttribute(const DomNode* node, const std::function<bool(const char*)>& matches) const {
    if (!IsElement(node)) return nullptr;
    for (const DomNode* attr : node->attributes) {
        if (matches(attr->name.c_str())) return attr->value.c_str();
    }
    return nullptr;
}

int WritableTree::SetText(DomNode* node, std::string text) {
    if (node == nullptr) return ErrorInvalidParameter;
    if (node->type == NodeTypeText) {
        node->value = std::move(text);
        return 0;
    }
    if (IsElementType(node->type)) {
        for (DomNode* child : node->children) {
            if (child->type == NodeTypeText) {
                child->value = std::move(text);
                return 0;
            }
        }
        DomNode* textNode = CreateText(std::move(text));
        textNode->parent = node;
        node->children.push_back(textNode);
        return 0;
    }
    return ErrorInvalidNodeType;
}

int WritableTree::SetAttribute(DomNode* node, std::string name, std::string value, bool create) {
    if (node == nullptr) return ErrorInvalidParameter;
    if (!IsElementType(node->type)) return ErrorInvalidNodeType;
    for (DomNode* attr : node->attributes) {
        if (attr->name == name) {
            attr->value = std::move(value);
            return 0;
        }
    }
    if (!create) return 0;
    if (node->attributes.size() >= MaxElementAttributes) return ErrorTooManyAttributes;
    DomNode* attr = CreateNode(NodeTypeAttribute);
    attr->name = std::move(name);
    attr->value = std::move(value);
    attr->parent = node;
    node->attributes.push_back(attr);
    return 0;
}

int WritableTree::SetAttributeList(DomNode* node, const std::vector<Attribute>& attributes) {
    if (node == nullptr) return ErrorInvalidParameter;
    if (!IsElementType(node->type)) return ErrorInvalidNodeType;
    std::vector<std::pair<std::string, std::string>> uniqueAttrs;
    for (const Attribute& entry : attributes) {
        if (entry.name.empty()) return ErrorInvalidParameter;
        bool updated = false;
        for (auto& existing : uniqueAttrs) {
            if (existing.first == entry.name) {
                existing.second = entry.value;
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (uniqueAttrs.size() >= MaxElementAttributes) return ErrorTooManyAttributes;
            uniqueAttrs.emplace_back(entry.name, entry.value);
        }
    }
    EraseAttributes(node);
    for (auto& entry : uniqueAttrs) {
        DomNode* attr = CreateNode(NodeTypeAttribute);
        attr->name = std::move(entry.first);
        attr->value = std::move(entry.second);
        attr->parent = node;
        node->attributes.push_back(attr);
    }
    return 0;
}

int WritableTree::RemoveAttribute(DomNode* node, const std::string& name) {
    if (node == nullptr) return ErrorInvalidParameter;
    if (!IsElementType(node->type)) return ErrorInvalidNodeType;
    for (auto it = node->attributes.begin(); it != node->attributes.end(); ++it) {
        if ((*it)->name == name) {
            DomNode* attr = *it;
            node->attributes.erase(it);
            owned.Erase(attr);
            return 0;
        }
    }
    return 0;
}

int WritableTree::RemoveAttributes(DomNode* node) {
    if (node == nullptr) return ErrorInvalidParameter;
    if (!IsElementType(node->type)) return ErrorInvalidNodeType;
    EraseAttributes(node);
    return 0;
}

}
