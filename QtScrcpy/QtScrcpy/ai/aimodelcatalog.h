#ifndef AIMODELCATALOG_H
#define AIMODELCATALOG_H

#include <QString>

namespace AiModelCatalog {

QString resolveWorkspaceRoot();
QString resolveAiModelDir();
QString defaultModelFileName();
QString resolveDefaultModelPath();
QString resolvePreferredModelPath(const QString &requestedPath = QString());
QString simplifyModelProbeError(const QString &errorText);
QString probeModelCompatibility(const QString &modelPath);

} // namespace AiModelCatalog

#endif // AIMODELCATALOG_H
