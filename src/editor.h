// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"
#include "preview.h"
#include "timeline.h"
#include <QAudioOutput>
#include <QMediaPlayer>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>

#include <QVBoxLayout>

class Editor : public QWidget {
    Q_OBJECT
public:
    explicit Editor(const Source &source);

private:
    void makePreview(QVBoxLayout *layout);
    void makeSettings(QVBoxLayout *layout);
    void makeOutput(QVBoxLayout *layout);
    void togglePlay();
    void restorePreset();
    void loadEncoders(QString preferred, bool gpu, bool force);
    void refreshCodecs(QString preferred, bool gpu);
    void savePreset() const;
    void updatePlan();
    void browse();
    void chooseDefault();
    void randomizeName();
    void start();
    void finish(const QString &path, const QString &error);

    Source source;
    Plan plan;
    QList<Encoder> encoders;
    bool checking = true;
    Export job;
    QAudioOutput audio;
    QMediaPlayer player;
    QWidget *controls = new QWidget;
    Preview *preview = new Preview;
    QLabel *position = new QLabel;
    Timeline *seek = new Timeline;
    QDoubleSpinBox *from = new QDoubleSpinBox, *to = new QDoubleSpinBox;
    QCheckBox *limited = new QCheckBox;
    QDoubleSpinBox *amount = new QDoubleSpinBox;
    QComboBox *codec = new QComboBox;
    QComboBox *format = new QComboBox, *resolution = new QComboBox, *fps = new QComboBox;
    QCheckBox *mute = new QCheckBox("Remove audio");
    QCheckBox *anonymize = new QCheckBox("Anonymize");
    QLabel *method = new QLabel;
    QLabel *summary = new QLabel, *status = new QLabel;
    QPushButton *play = new QPushButton;
    QMap<int, QPushButton *> sizes;
    QList<QPushButton *> crops;
    QLineEdit *destination;
    QPushButton *preferencesButton = new QPushButton;
    QProgressBar *progress = new QProgressBar;
    QPushButton *save = new QPushButton, *cancel = new QPushButton("Cancel");
    QPushButton *open = new QPushButton("Open video"), *folder = new QPushButton("Open folder");
    QString outputBase, suggested, saved;
    QString previousName;
};
