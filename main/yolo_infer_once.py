import os
os.environ["RKNN_LOG_LEVEL"] = "0"

import cv2
from rknnpool.rknnpool_ld import rknnPoolExecutor
from func.func_yolov8_optimize import myFunc

import sys
from io import StringIO

def main():
    buf = StringIO()
    sys.stdout = buf

    out_win = "output_style_full_screen"
    cap = cv2.VideoCapture("/dev/video23")
    modelPath = "/root/rknnModel/best.rknn"
    TPEs = 1

    pool = rknnPoolExecutor(
        rknnModel=modelPath,
        TPEs=TPEs,
        func=myFunc
    )

    if cap.isOpened():
        for i in range(TPEs + 1):
            ret, frame = cap.read()
            if not ret:
                cap.release()
                pool.release()
                return "PLANT:0 DISEASE:0"
            pool.put(frame)

    ret, frame = cap.read()
    plant_flag = 0
    disease_flag = 0
    if ret:
        pool.put(frame)
        frame_out, disease, plant, worm, flag = pool.get()
        if flag:
            plant_flag = 1 if plant else 0
            disease_flag = 1 if (disease or worm) else 0

    cap.release()
    cv2.destroyAllWindows()
    pool.release()

    sys.stdout = sys.__stdout__
    return f"PLANT:{plant_flag} DISEASE:{disease_flag}"

if __name__ == "__main__":
    res = main()
    print(res)