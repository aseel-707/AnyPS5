# libSceAgcDriver

## add Functional

- [Waits satisfied at submission](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/Submission.cpp) (libSceAgcDriver) - a WAIT_REG_MEM whose label satisfies it when it is submitted passes later even if the label has changed since. While another queue still has an unfinished submission storing to the label, this holds only if the latest store to the label that each such queue has executed satisfies the wait when the wait is reached. Cases not covered: a wait whose queue reaches it before the other queue executes its store still reads the old value from guest memory and passes; a satisfying store counts as executed once it is recorded, which can be before it lands; a later submission of that queue which resets the label before the wait is reached keeps the wait open until a new store; and a store that only an indirect buffer read again at execution contains is matched against the waits of its own queue only.
