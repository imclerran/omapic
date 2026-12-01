// omapic - a photo gallery with tagging and slideshows
// Copyright (C) 2026 Ian McLerran
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QAbstractListModel>
#include <QQmlEngine>
#include <QSet>
#include <QVector>

#include "photo.h"

class TagModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Library")
    Q_PROPERTY(QList<int> selectedTagIds READ selectedTagIds NOTIFY selectionChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        NameRole,
        CountRole,
        SelectedRole,
        CategoryIdRole,
        CategoryNameRole,
        ColorSlotRole,
        AutomaticRole,
    };

    explicit TagModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setTags(const QVector<TagInfo> &tags);
    QStringList names() const;

    QList<int> selectedTagIds() const;
    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void clearSelection();
    // The tag id at a row. QML delegates can't read the "id" role as `model.id`
    // (`id` is reserved), so a picker that tracks its own selection uses this.
    Q_INVOKABLE int idAt(int row) const;

signals:
    void selectionChanged();

private:
    QVector<TagInfo> m_tags;
    QSet<int> m_selected;
};
