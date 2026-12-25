# libSceAgcDriver

## add Functional

- [Waits satisfied at submission](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/Submission.cpp) (libSceAgcDriver) - a WAIT_REG_MEM whose label satisfies it when it is submitted passes later even if the label has changed since, unless a submission entered before it, on any queue, still has a store to that label to execute. Three cases are not covered: a wait whose queue reaches it before the other queue executes its store still reads the old value from guest memory and passes; a store counts as executed once its submission completes, which can be before a recorded label lands; and a store that only an indirect buffer read again at execution contains is matched against the waits of its own queue only.
