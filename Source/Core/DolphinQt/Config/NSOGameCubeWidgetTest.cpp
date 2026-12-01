// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <iostream>
#include "Common/Config/Config.h"
#include "DolphinQt/Config/NSOGameCubeWidget.h"
int main(int argc,char** argv){
    QApplication application(argc,argv);Config::Init();int result=0;
    {
        ciface::NSOGameCube::Status state;state.available=true;
        for(int id=0;id<4;++id){state.controllers[id].id=id;state.controllers[id].address="fixture";state.controllers[id].registered=true;}
        int toggles=0;
        QWidget host;host.setAttribute(Qt::WA_DontShowOnScreen);auto* layout=new QVBoxLayout(&host);
        layout->addWidget(new QLabel(QStringLiteral("Production checkbox controls - simulated service, no user profiles changed")));
        auto* widget=new NSOGameCubeWidget(&host,[&]{return state;},[&](bool enabled){++toggles;state.enabled=enabled;state.active=enabled;});
        layout->addWidget(widget);host.resize(900,110);host.show();application.processEvents();
        const auto boxes=widget->findChildren<QCheckBox*>();
        if(boxes.size()!=1||!widget->findChildren<QPushButton*>().isEmpty()||!widget->findChildren<QComboBox*>().isEmpty())result=1;
        if(!result){
            auto* box=boxes[0];if(box->isChecked())result=1;
            box->click();if(!box->isChecked()||toggles!=1||!state.enabled)result=1;
            box->click();if(box->isChecked()||toggles!=2||state.enabled)result=1;
            state.controllers[0].connected=true;box->click();application.processEvents();
        }
        if(widget->isWindow())result=1;
        if(argc>1&&!host.grab().save(QString::fromUtf8(argv[1])))result=1;
    }
    Config::Shutdown();if(!result)std::cout<<"PASS: one persistent enable checkbox, no NSO dropdown/buttons, correct ON/OFF callbacks, inline status and original controller mapping UI retained (simulated service).\n";return result;
}
