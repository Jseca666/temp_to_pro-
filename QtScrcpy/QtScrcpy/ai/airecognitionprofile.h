#ifndef AIRECOGNITIONPROFILE_H
#define AIRECOGNITIONPROFILE_H

#include <QString>

namespace AiRecognitionProfile {

QString stableProfileName();
QString defaultModelFileName();
QString stableProfileSummary();
void applyDefaultProcessEnvironment();

} // namespace AiRecognitionProfile

#endif // AIRECOGNITIONPROFILE_H
