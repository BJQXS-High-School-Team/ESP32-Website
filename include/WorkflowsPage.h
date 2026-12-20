// The /workflows page: what the board will do on its own, and when.
//
// A schedule is the one feature that acts while nobody is looking, so the page has
// to answer three questions without a click: what runs, when it runs next, and what
// the last run produced. The answer of every run is published as a page, and that
// link is the fourth column.
#ifndef WORKFLOWSPAGE_H
#define WORKFLOWSPAGE_H

#include "NativeText.h"

namespace WorkflowsPage {

String html(const String& apIp);

}  // namespace WorkflowsPage

#endif  // WORKFLOWSPAGE_H
