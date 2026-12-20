// The /skills page: the catalog, the on/off switches, and a preview of exactly
// what one question would inject.
//
// The preview is the point of the page. A skill is prompt text, so there is
// nothing to see on the device; being able to type a question and read the block
// the model would receive is the only way an operator can tell whether a keyword
// list is doing its job.
#ifndef SKILLSPAGE_H
#define SKILLSPAGE_H

#include "NativeText.h"

namespace SkillsPage {

String html(const String& apIp);

}  // namespace SkillsPage

#endif  // SKILLSPAGE_H
