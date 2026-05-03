package com.genymobile.scrcpy.control;

final class PrecisePoint {

    private final double x;
    private final double y;

    PrecisePoint(double x, double y) {
        this.x = x;
        this.y = y;
    }

    double getX() {
        return x;
    }

    double getY() {
        return y;
    }

    @Override
    public String toString() {
        return "PrecisePoint{" + "x=" + x + ", y=" + y + '}';
    }
}
