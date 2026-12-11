#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cerrno>
#include <stdexcept>

namespace {

struct GuestQueueElement {
    GuestQueueElement* q_forw;
    GuestQueueElement* q_back;
};

}

extern "C" void APS5_VABI insque_nid_postfix(void* element, void* pred) {
    if (element == nullptr) {
        throw std::runtime_error("insque: null element");
    }
    const int savedErrno = errno;
    auto* const elem = static_cast<GuestQueueElement*>(element);
    if (pred == nullptr) {
        const GuestQueueElement empty{nullptr, nullptr};
        if (!GuestCopyOut_nid_no_patch(elem, &empty, sizeof(empty))) {
            errno = savedErrno;
            throw std::runtime_error("insque: unwritable element");
        }
        errno = savedErrno;
        return;
    }
    auto* const p = static_cast<GuestQueueElement*>(pred);
    GuestQueueElement predNode{};
    if (!GuestCopyIn_nid_no_patch(&predNode, p, sizeof(predNode))) {
        errno = savedErrno;
        throw std::runtime_error("insque: unreadable predecessor");
    }
    auto* const next = predNode.q_forw;
    const GuestQueueElement elemNode{next, p};
    if (!GuestCopyOut_nid_no_patch(elem, &elemNode, sizeof(elemNode))) {
        errno = savedErrno;
        throw std::runtime_error("insque: unwritable element");
    }
    if (next != nullptr) {
        if (!GuestCopyOut_nid_no_patch(&next->q_back, &elem, sizeof(elem))) {
            errno = savedErrno;
            throw std::runtime_error("insque: unwritable successor");
        }
    }
    if (!GuestCopyOut_nid_no_patch(&p->q_forw, &elem, sizeof(elem))) {
        errno = savedErrno;
        throw std::runtime_error("insque: unwritable predecessor");
    }
    errno = savedErrno;
}

extern "C" void APS5_VABI remque_nid_postfix(void* element) {
    if (element == nullptr) {
        throw std::runtime_error("remque: null element");
    }
    const int savedErrno = errno;
    auto* const elem = static_cast<GuestQueueElement*>(element);
    GuestQueueElement elemNode{};
    if (!GuestCopyIn_nid_no_patch(&elemNode, elem, sizeof(elemNode))) {
        errno = savedErrno;
        throw std::runtime_error("remque: unreadable element");
    }
    if (elemNode.q_forw != nullptr) {
        if (!GuestCopyOut_nid_no_patch(&elemNode.q_forw->q_back, &elemNode.q_back, sizeof(elemNode.q_back))) {
            errno = savedErrno;
            throw std::runtime_error("remque: unwritable successor");
        }
    }
    if (elemNode.q_back != nullptr) {
        if (!GuestCopyOut_nid_no_patch(&elemNode.q_back->q_forw, &elemNode.q_forw, sizeof(elemNode.q_forw))) {
            errno = savedErrno;
            throw std::runtime_error("remque: unwritable predecessor");
        }
    }
    errno = savedErrno;
}
