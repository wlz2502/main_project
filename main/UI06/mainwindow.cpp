#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QTimer>
#include <QDebug>
#include <QMessageBox>
#include <QDateTime>
#include <QProcessEnvironment> 

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
    , process(nullptr)
    , camera(nullptr)
    , videoTimer(nullptr)
    , car(nullptr)
    , aiTimer(nullptr)
    , aiProcess(nullptr)
    , stopTimer(nullptr)
    , totalPlants(0)
    , totalHealthy(0)
    , inferenceCount(0)
    , isAIPaused(false)  
{
    ui->setupUi(this);
    connect(ui->button_exit, &QPushButton::clicked, this, &MainWindow::close);

    QTimer *sensorTimer = new QTimer(this);
    connect(sensorTimer, &QTimer::timeout, this, &MainWindow::updateSensorData);
    sensorTimer->start(2000);
    updateSensorData();

    camera = new Camera01(this);
    if (camera->init(640, 480)) {
        qDebug() << "摄像头启动成功";
        videoTimer = new QTimer(this);
        connect(videoTimer, &QTimer::timeout, this, &MainWindow::updateVideo);
        videoTimer->start(33);
    } else {
        qDebug() << "摄像头启动失败";
        ui->label_camera->setText("摄像头未连接");
    }

    Motor *fl = new Motor(2, 182, 180);
    Motor *fr = new Motor(1, 174, 172);
    Motor *rl = new Motor(6, 183, 181);
    Motor *rr = new Motor(7, 175, 173);
    car = new MecanumCar(fl, fr, rl, rr, 35.0);

    connect(ui->button_turnon, &QPushButton::clicked,
            this, &MainWindow::onTurnOnClicked);

    ui->label_plantsum->setText("植株数: 0");
    ui->label_passplant->setText("健康植株数: 0");
    ui->label_passrate->setText("合格率: 0%");
}

MainWindow::~MainWindow()
{
    if (process && process->state() == QProcess::Running) {
        process->kill();
    }
    if (camera) {
        camera->release();
        delete camera;
        camera = nullptr;
    }
    if (aiProcess && aiProcess->state() == QProcess::Running) {
        aiProcess->kill();
        aiProcess->waitForFinished(1000);
    }
    if (car) {
        delete car;
        car = nullptr;
    }
    delete ui;
}

void MainWindow::updateSensorData()
{
    if (process && process->state() == QProcess::Running) {
        return;
    }
    if (process) {
        process->deleteLater();
        process = nullptr;
    }
    process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &MainWindow::onSensorDataRead);
    process->start("sudo", QStringList() << "python3" << "/root/lastsensor.py");
    QTimer::singleShot(3000, [this]() {
        if (process && process->state() == QProcess::Running) {
            process->kill();
            ui->label_temp->setText("温度: --");
            ui->label_humi->setText("湿度: --");
            ui->label_light->setText("光强: --");
        }
    });
}

void MainWindow::onSensorDataRead(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        process->deleteLater();
        process = nullptr;
        return;
    }
    QString output = process->readAllStandardOutput().trimmed();
    QStringList parts = output.split(',');
    if (parts.size() == 3) {
        bool ok1, ok2, ok3;
        double temp = parts[0].toDouble(&ok1);
        double humi = parts[1].toDouble(&ok2);
        int light = parts[2].toInt(&ok3);
        if (ok1 && ok2 && ok3) {
            ui->label_temp->setText(QString("温度: %1 摄氏度").arg(temp, 0, 'f', 1));
            ui->label_humi->setText(QString("湿度: %1 %RH").arg(humi, 0, 'f', 1));
            ui->label_light->setText(QString("光强: %1 Lux").arg(light));
        }
    }
    process->deleteLater();
    process = nullptr;
}

void MainWindow::updateVideo()
{
    if (isAIPaused) {
        return;
    }

    if (!camera || !camera->isOpened()) {
        return;
    }
    QImage frame = camera->getFrame();
    if (frame.isNull()) {
        return;
    }
    QPixmap pix = QPixmap::fromImage(frame);
    ui->label_camera->setPixmap(pix.scaled(ui->label_camera->size(),
                                           Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation));
}

void MainWindow::pauseCamera()
{
    if (!isAIPaused) {
        qDebug() << "暂停摄像头，释放资源给AI推理";
        isAIPaused = true;

        if (videoTimer) {
            videoTimer->stop();
        }

        if (camera && camera->isOpened()) {
            camera->release();
        }

        ui->label_camera->setText("AI 推理中...");
    }
}

void MainWindow::resumeCamera()
{
    if (isAIPaused) {
        qDebug() << "恢复摄像头";
        isAIPaused = false;

        if (camera && !camera->isOpened()) {
            if (camera->init(640, 480)) {
                qDebug() << "摄像头重新初始化成功";
            } else {
                qDebug() << "摄像头重新初始化失败";
                ui->label_camera->setText("摄像头连接失败");
                return;
            }
        }

        if (videoTimer) {
            videoTimer->start(33);
        }
    }
}

void MainWindow::onTurnOnClicked()
{
    ui->button_turnon->setEnabled(false);

    totalPlants = 0;
    totalHealthy = 0;
    inferenceCount = 0;
    ui->label_plantsum->setText("植株数: 0");
    ui->label_passplant->setText("健康植株数: 0");
    ui->label_passrate->setText("合格率: 0%");

    car->startForward(70);

    aiTimer = new QTimer(this);
    connect(aiTimer, &QTimer::timeout, this, &MainWindow::startAIInference);
    aiTimer->start(10000);

    QTimer::singleShot(100, this, &MainWindow::startAIInference);

    stopTimer = new QTimer(this);
    stopTimer->setSingleShot(true);
    connect(stopTimer, &QTimer::timeout, this, &MainWindow::stopInspection);
    stopTimer->start(45000);
}

void MainWindow::startAIInference()
{
    if (inferenceCount >= MAX_INFERENCES) {
        if (aiTimer) {
            aiTimer->stop();
        }
        return;
    }

    if (aiProcess && aiProcess->state() == QProcess::Running) {
        qDebug() << "上次推理未完成，跳过";
        return;
    }

    pauseCamera();

    if (aiProcess) {
        aiProcess->deleteLater();
        aiProcess = nullptr;
    }

    aiProcess = new QProcess(this);

    aiProcess->setWorkingDirectory("/root");
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONUNBUFFERED", "1");
    aiProcess->setProcessEnvironment(env);

    connect(aiProcess, &QProcess::readyReadStandardError,
            this, [this]() {
                if (aiProcess) {
                    QString err = aiProcess->readAllStandardError();
                    qDebug() << "AI 错误:" << err.trimmed();
                }
            });

    connect(aiProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &MainWindow::onAIInferenceFinished);

    qDebug() << "启动AI推理，工作目录:" << aiProcess->workingDirectory();
    aiProcess->start("python3", QStringList() << "/root/yolo_infer_once.py");

    if (!aiProcess->waitForStarted(3000)) {
        qDebug() << "AI进程启动失败";
        resumeCamera();  // 启动失败也要恢复摄像头
        aiProcess->deleteLater();
        aiProcess = nullptr;
        return;
    }

    QTimer::singleShot(30000, [this]() {
        if (aiProcess && aiProcess->state() == QProcess::Running) {
            aiProcess->kill();
            qDebug() << "AI 推理超时";
            resumeCamera();  // 超时也要恢复摄像头
        }
    });

    inferenceCount++;  // 已推理次数 +1
    qDebug() << "开始第" << inferenceCount << "次推理";
}

void MainWindow::onAIInferenceFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    QString output = aiProcess->readAllStandardOutput().trimmed();
    QString error = aiProcess->readAllStandardError().trimmed();

    qDebug() << "===== AI 推理完成 =====";
    qDebug() << "退出码:" << exitCode;
    qDebug() << "标准输出:" << output;
    qDebug() << "标准错误:" << error;
    qDebug() << "=====================";

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        if (output.contains("PLANT:") && output.contains("DISEASE:")) {
            qDebug() << "尽管退出码异常，但输出有效，继续解析";
        } else {
            qDebug() << "AI 推理失败";
            resumeCamera();  
            aiProcess->deleteLater();
            aiProcess = nullptr;
            return;
        }
    }

    if (output.isEmpty()) {
        qDebug() << "输出为空，可能脚本执行失败";
        resumeCamera();
        aiProcess->deleteLater();
        aiProcess = nullptr;
        return;
    }

    int plant = 0, disease = 0;
    QStringList parts = output.split(' ');
    for (const QString &p : parts) {
        if (p.startsWith("PLANT:")) {
            plant = p.mid(6).toInt();
        } else if (p.startsWith("DISEASE:")) {
            disease = p.mid(8).toInt();
        }
    }
    qDebug() << "解析结果: PLANT=" << plant << " DISEASE=" << disease;

    if (plant == 1 || disease==1) {
        totalPlants++;
        if (disease == 0) {
            totalHealthy++;
        }
    }

    ui->label_plantsum->setText(QString("植株数: %1").arg(totalPlants));
    ui->label_passplant->setText(QString("健康植株数: %1").arg(totalHealthy));
    double rate = (totalPlants > 0) ? (totalHealthy * 100.0 / totalPlants) : 0.0;
    ui->label_passrate->setText(QString("合格率: %1%").arg(rate, 0, 'f', 1));

    resumeCamera();

    aiProcess->deleteLater();
    aiProcess = nullptr;
}

void MainWindow::stopInspection()
{
    car->stop();

    if (aiTimer) {
        aiTimer->stop();
        aiTimer->deleteLater();
        aiTimer = nullptr;
    }

    if (aiProcess && aiProcess->state() == QProcess::Running) {
        aiProcess->kill();
        aiProcess->deleteLater();
        aiProcess = nullptr;
    }

    if (stopTimer) {
        stopTimer->deleteLater();
        stopTimer = nullptr;
    }

    resumeCamera();

    ui->button_turnon->setEnabled(true);
}

void MainWindow::onClearClicked()
{
    totalPlants = 0;
    totalHealthy = 0;
    inferenceCount = 0;
    ui->label_plantsum->setText("植株数: 0");
    ui->label_passplant->setText("健康植株数: 0");
    ui->label_passrate->setText("合格率: 0%");
}
