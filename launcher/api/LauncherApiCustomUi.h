// SPDX-License-Identifier: GPL-3.0-only

#pragma once

class QJsonObject;
class QString;

/** Expose the per-instance Custom UI JSON/JS panel runtime through the headless API. */
QJsonObject runInstanceCustomUiOperation(const QString& action, const QJsonObject& parameters);
