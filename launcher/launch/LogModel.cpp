#include "LogModel.h"

LogModel::LogModel(QObject* parent) : QAbstractListModel(parent)
{
    m_content.resize(m_maxLines);
}

int LogModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;

    return m_numLines;
}

QVariant LogModel::data(const QModelIndex& index, int role) const
{
    if (index.row() < 0 || index.row() >= m_numLines)
        return QVariant();

    auto row = index.row();
    auto realRow = (row + m_firstLine) % m_maxLines;
    if (role == Qt::DisplayRole || role == Qt::EditRole) {
        return m_content[realRow].line;
    }
    if (role == LevelRole) {
        return static_cast<int>(m_content[realRow].level.value());
    }

    return QVariant();
}

void LogModel::append(MessageLevel level, QString line)
{
    if (m_suspended) {
        return;
    }
    int lineNum = (m_firstLine + m_numLines) % m_maxLines;
    // overflow
    if (m_numLines == m_maxLines) {
        if (m_stopOnOverflow) {
            // nothing more to do, the buffer is full
            return;
        }
        beginRemoveRows(QModelIndex(), 0, 0);
        m_firstLine = (m_firstLine + 1) % m_maxLines;
        m_numLines--;
        endRemoveRows();
    } else if (m_numLines == m_maxLines - 1 && m_stopOnOverflow) {
        level = MessageLevel::Fatal;
        line = m_overflowMessage;
    }
    beginInsertRows(QModelIndex(), m_numLines, m_numLines);
    m_numLines++;
    m_content[lineNum].level = level;
    m_content[lineNum].line = line;
    endInsertRows();
}

void LogModel::suspend(bool suspend)
{
    m_suspended = suspend;
}

bool LogModel::suspended()
{
    return m_suspended;
}

void LogModel::clear()
{
    beginResetModel();
    m_firstLine = 0;
    m_numLines = 0;
    endResetModel();
}

QString LogModel::toPlainText()
{
    QString out;
    out.reserve(m_numLines * 80);
    for (int i = 0; i < m_numLines; i++) {
        QString& line = m_content[(m_firstLine + i) % m_maxLines].line;
        out.append(line + '\n');
    }
    out.squeeze();
    return out;
}

void LogModel::setMaxLines(int maxLines)
{
    maxLines = qMax(1, maxLines);
    if (maxLines == m_maxLines)
        return;
    if (m_firstLine == 0 && m_numLines <= maxLines) {
        m_content.resize(maxLines);
        m_maxLines = maxLines;
        return;
    }

    // Keep the newest rows in display order, including when the buffer has wrapped.
    const int removed = qMax(0, m_numLines - maxLines);
    QList<entry> content;
    content.resize(maxLines);
    for (int i = removed; i < m_numLines; ++i)
        content[i - removed] = m_content[(m_firstLine + i) % m_maxLines];

    if (removed)
        beginRemoveRows(QModelIndex(), 0, removed - 1);
    m_content.swap(content);
    m_numLines -= removed;
    m_firstLine = 0;
    m_maxLines = maxLines;
    if (removed)
        endRemoveRows();
}

int LogModel::getMaxLines()
{
    return m_maxLines;
}

void LogModel::setStopOnOverflow(bool stop)
{
    m_stopOnOverflow = stop;
}

void LogModel::setOverflowMessage(const QString& overflowMessage)
{
    m_overflowMessage = overflowMessage;
}

void LogModel::setLineWrap(bool state)
{
    if (m_lineWrap != state) {
        m_lineWrap = state;
    }
}

bool LogModel::wrapLines() const
{
    return m_lineWrap;
}

void LogModel::setColorLines(bool state)
{
    if (m_colorLines != state) {
        m_colorLines = state;
    }
}

bool LogModel::colorLines() const
{
    return m_colorLines;
}

bool LogModel::isOverFlow()
{
    return m_numLines >= m_maxLines && m_stopOnOverflow;
}

MessageLevel LogModel::previousLevel()
{
    if (m_numLines > 0) {
        return m_content[(m_firstLine + m_numLines - 1) % m_maxLines].level;
    }
    return MessageLevel::Unknown;
}
